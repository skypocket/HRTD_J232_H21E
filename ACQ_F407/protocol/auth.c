/**
 * @file auth.c
 * @brief 业务 HMAC 输入和紧凑广播规范化
 * @details 与加密提供者解耦，逐字节建立认证输入。密码实现由适配器供给。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "auth.h"

#include <string.h>

enum {
    VERSION = 1U,
    SLE_PLAN = 0x11U,
    SLE_RECORD = 0x12U,
    PLAN_NORMAL_LENGTH = 24U,
    PLAN_UPLOAD_LENGTH = 44U,
    PLAN_PREFIX = 8U,
    UPLOAD_PREFIX = 12U,
    PLAN_EXTENDED_PREFIX = 28U,
    RECORD_PREFIX = 32U,
    COMPACT_PREFIX_MAX = 32U,
    DOMAIN_MAX = 14U,
    MODE_UPLOAD = 2U,
    NODE_MASK = 7U,
    NETWORK_PREFIX = 6U,
    COMMON_PREFIX = 10U,
    EVENT_NS_LIMIT = 1000000000U,
    NODE_MAX = 3U
};

/** @brief 读取小端半字。 @param[in] bytes 包含两个字节。 @return 字段值。 */
static uint16_t read_le16(const uint8_t *bytes)
{
    return (uint16_t)(bytes[0] | ((uint16_t)bytes[1] << 8));
}

/** @brief 读取小端字而不依赖内存对齐。 @param[in] bytes 包含四个字节。 @return 字段值。 */
static uint32_t read_le32(const uint8_t *bytes)
{
    return read_le16(bytes) | ((uint32_t)read_le16(bytes + 2) << 16);
}

/** @brief 写入小端半字。 @param[out] bytes 两字节容量。 @param[in] value 字段值。 */
static void write_le16(uint8_t *bytes, uint16_t value)
{
    bytes[0] = (uint8_t)value;
    bytes[1] = (uint8_t)(value >> 8);
}

/** @brief 写入小端字。 @param[out] bytes 四字节容量。 @param[in] value 字段值。 */
static void write_le32(uint8_t *bytes, uint32_t value)
{
    write_le16(bytes, (uint16_t)value);
    write_le16(bytes + 2, (uint16_t)(value >> 16));
}

/**
 * @brief 在相同工作量下比较所有标签字节，避免首个失配位置影响返回路径。
 * @param[in] computed 计算结果，固定 16 字节。
 * @param[in] supplied 收到的标签，固定 16 字节。
 * @return 两个标签相等时为 true。
 */
static bool tag_equals(const uint8_t *computed, const uint8_t *supplied)
{
    uint8_t diff = 0U;

    for (size_t i = 0U; i < AUTH_TAG_BYTES; ++i) {
        diff |= (uint8_t)(computed[i] ^ supplied[i]);
    }

    return diff == 0U;
}

/** @brief 核对认证基础配置。 @param[in] context 入网与授时上下文。 @return 可验证节点广播时为 true。 */
static bool valid_context(const auth_context_t *context)
{
    return context->hmac != NULL && context->session != 0U &&
           context->node >= 1U && context->node <= NODE_MAX;
}

/** @brief 拼接传输身份及原始通用消息头，在认证成功之前不暴露正文。 */
bool auth_verify_message(const auth_context_t *context, const auth_address_t *address,
                          const uint8_t *key, const uint8_t *bytes, size_t length,
                          auth_message_t *message)
{
    uint8_t input[COMMON_PREFIX + AUTH_MESSAGE_MAX - AUTH_TAG_BYTES];
    uint8_t computed[AUTH_TAG_BYTES];

    if (!valid_context(context) || key == NULL || length < AUTH_MESSAGE_HEADER + AUTH_TAG_BYTES ||
        length > AUTH_MESSAGE_MAX || bytes[0] != VERSION) {
        return false;
    }

    uint16_t body_length = read_le16(bytes + 2);
    size_t covered = length - AUTH_TAG_BYTES;

    if (body_length != covered - AUTH_MESSAGE_HEADER) {
        return false;
    }

    write_le32(input, context->network);
    write_le16(input + 4, context->session);
    input[6] = address->source;
    input[7] = address->destination;
    write_le16(input + 8, address->message_id);
    memcpy(input + COMMON_PREFIX, bytes, covered);
    if (!context->hmac(key, input, COMMON_PREFIX + covered, computed) ||
        !tag_equals(computed, bytes + covered)) {
        return false;
    }

    message->opcode = bytes[1];
    message->length = body_length;
    message->transaction = read_le32(bytes + 4);
    message->counter = read_le32(bytes + 8);
    message->body = bytes + AUTH_MESSAGE_HEADER;
    return true;
}

/**
 * @brief 按与接收端相同的顺序构造头部、正文和 HMAC 标签。
 * @param[in] context 网络、会话和 HMAC 提供者。
 * @param[in] address 传输层地址及消息编号。
 * @param[in] key 本方向业务密钥。
 * @param[in] opcode 业务操作码。
 * @param[in] transaction 业务事务号。
 * @param[in] counter 本机递增计数器。
 * @param[in] body 业务正文，长度为零时可为空。
 * @param[in] body_length 正文字节数。
 * @param[out] bytes 完整消息输出区。
 * @param[in] capacity 输出区容量。
 * @param[out] out_length 成功时写入总长度。
 * @return 参数合法、容量足够且 HMAC 计算成功时为 true。
 * @note 认证输入包含传输身份和完整的 12 字节头加正文，不包含标签自身。
 */
bool auth_sign_message(const auth_context_t *context, const auth_address_t *address,
                       const uint8_t *key, uint8_t opcode, uint32_t transaction,
                       uint32_t counter, const uint8_t *body, uint16_t body_length,
                       uint8_t *bytes, size_t capacity, size_t *out_length)
{
    enum { MAX_BODY = AUTH_MESSAGE_MAX - AUTH_MESSAGE_HEADER - AUTH_TAG_BYTES };
    uint8_t input[COMMON_PREFIX + AUTH_MESSAGE_MAX - AUTH_TAG_BYTES];
    uint8_t computed[AUTH_TAG_BYTES];
    size_t covered = (size_t)AUTH_MESSAGE_HEADER + body_length;
    size_t total = covered + AUTH_TAG_BYTES;

    if (!valid_context(context) || address == NULL || key == NULL ||
        bytes == NULL || out_length == NULL || body_length > MAX_BODY ||
        (body_length != 0U && body == NULL) || capacity < total) {
        return false;
    }

    bytes[0] = VERSION;
    bytes[1] = opcode;
    write_le16(bytes + 2, body_length);
    write_le32(bytes + 4, transaction);
    write_le32(bytes + 8, counter);
    if (body_length != 0U) {
        memcpy(bytes + AUTH_MESSAGE_HEADER, body, body_length);
    }

    write_le32(input, context->network);
    write_le16(input + 4, context->session);
    input[6] = address->source;
    input[7] = address->destination;
    write_le16(input + 8, address->message_id);
    memcpy(input + COMMON_PREFIX, bytes, covered);
    if (!context->hmac(key, input, COMMON_PREFIX + covered, computed)) {
        return false;
    }

    memcpy(bytes + covered, computed, AUTH_TAG_BYTES);
    *out_length = total;
    return true;
}

/** @brief 紧凑 HMAC 用域字节及前缀，不把域字符串的终止符纳入线格式。 */
typedef struct {
    const char *domain;
    size_t domain_length;
    size_t prefix_length;
    const uint8_t *tag;
    size_t node_length;
} compact_spec_t;

/**
 * @brief 为计划、上传授权或录波授权建立各自的认证输入。
 * @param[in] context 网络和时域。
 * @param[in] key 对应的 32 字节密钥。
 * @param[in] bytes 从 kind_ver 开始的紧凑前缀。
 * @param[in] spec 域、前缀、标签及节点地址的位置约定。
 * @return HMAC 校验通过时为 true。
 */
static bool compact_tag(const auth_context_t *context, const uint8_t *key,
                        const uint8_t *bytes, const compact_spec_t *spec)
{
    uint8_t input[DOMAIN_MAX + NETWORK_PREFIX + COMPACT_PREFIX_MAX + 1U];
    uint8_t computed[AUTH_TAG_BYTES];
    size_t length = spec->domain_length + NETWORK_PREFIX + spec->prefix_length;

    memcpy(input, spec->domain, spec->domain_length);
    uint8_t *prefix = input + spec->domain_length;

    write_le32(prefix, context->network);
    write_le16(prefix + 4, context->time_domain);
    memcpy(prefix + NETWORK_PREFIX, bytes, spec->prefix_length);
    if (spec->node_length != 0U) {
        input[length] = (uint8_t)context->node;
        ++length;
    }

    return key != NULL && context->hmac(key, input, length, computed) &&
           tag_equals(computed, spec->tag);
}

/** @brief 核对计划组标签后，另按本机密钥判断被选中节点是否取得上传授权。 */
bool auth_verify_plan(const auth_context_t *context, const uint8_t *group_key,
                       const uint8_t *node_key, const uint8_t *bytes, size_t length,
                       auth_plan_t *plan)
{
    if (!valid_context(context) || (length != PLAN_NORMAL_LENGTH && length != PLAN_UPLOAD_LENGTH) ||
        bytes[0] != SLE_PLAN || read_le16(bytes + 1) != context->session ||
        read_le32(bytes + 3) != context->round || (bytes[7] >> 5) != 0U) {
        return false;
    }

    uint8_t mask = bytes[7] & NODE_MASK;
    uint8_t mode = bytes[7] >> 3;
    bool upload = mode == MODE_UPLOAD;
    bool one_target = mask != 0U && (mask & (mask - 1U)) == 0U;

    if (mode > MODE_UPLOAD || (mode == 0U && mask != 0U) ||
        (upload && (!one_target || length != PLAN_UPLOAD_LENGTH)) ||
        (!upload && length != PLAN_NORMAL_LENGTH)) {
        return false;
    }

    size_t prefix = upload ? PLAN_EXTENDED_PREFIX : PLAN_PREFIX;
    const compact_spec_t group = { "H21E_PLAN_V1", sizeof("H21E_PLAN_V1") - 1U,
                                   prefix, bytes + prefix, 0U };

    if (!compact_tag(context, group_key, bytes, &group)) {
        return false;
    }

    plan->mode = mode;
    plan->mask = mask;
    plan->lease_id = upload ? read_le32(bytes + PLAN_PREFIX) : 0U;
    plan->upload_authorized = false;
    if (upload && mask == (1U << (context->node - 1U))) {
        const compact_spec_t upload_spec = { "H21E_UPLOAD_V1", sizeof("H21E_UPLOAD_V1") - 1U,
                                             UPLOAD_PREFIX, bytes + UPLOAD_PREFIX, 0U };
        plan->upload_authorized = compact_tag(context, node_key, bytes, &upload_spec);
    }

    return true;
}

/**
 * @brief 求掩码中目标数，用于校验标签总长及定位本机标签。
 * @param[in] mask 低三位为有效目标位。
 * @return 低三位中为 1 的位数。
 */
static unsigned int count_targets(unsigned int mask)
{
    return (mask & 1U) + ((mask >> 1U) & 1U) + ((mask >> 2U) & 1U);
}

/** @brief 只取本机目标标签，再复制成单播和组播共用的字节序与事务字段。 */
bool auth_verify_record(const auth_context_t *context, const uint8_t *node_key,
                         const uint8_t *bytes, size_t length, auth_record_t *record)
{
    if (!valid_context(context) || length < RECORD_PREFIX + AUTH_TAG_BYTES ||
        bytes[0] != SLE_RECORD || read_le16(bytes + 1) != context->session ||
        read_le32(bytes + 3) != context->round || (bytes[7] >> 4U) != 0U ||
        read_le32(bytes + 24U) >= EVENT_NS_LIMIT) {
        return false;
    }

    unsigned int target = 1U << (context->node - 1U);
    unsigned int mask = bytes[7] & NODE_MASK;
    unsigned int preceding = count_targets(mask & (target - 1U));

    if ((mask & target) == 0U || length != RECORD_PREFIX + count_targets(mask) * AUTH_TAG_BYTES) {
        return false;
    }

    const compact_spec_t spec = { "H21E_RECORD_V1", sizeof("H21E_RECORD_V1") - 1U,
                                  RECORD_PREFIX,
                                  bytes + RECORD_PREFIX + preceding * AUTH_TAG_BYTES, 1U };

    if (!compact_tag(context, node_key, bytes, &spec)) {
        return false;
    }

    record->transaction = read_le32(bytes + 8U);
    memcpy(record->body, bytes + 12U, 8U);
    write_le16(record->body + 8U, context->time_domain);
    memcpy(record->body + 10U, bytes + 20U, 12U);
    record->body[22] = (bytes[7] >> 3U) & 1U;
    record->reserved = 0U;
    return true;
}
