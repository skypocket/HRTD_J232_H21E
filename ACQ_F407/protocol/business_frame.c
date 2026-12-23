/**
 * @file business_frame.c
 * @brief 无 MAC 的 H21E 业务消息和紧凑广播格式
 * @details 所有帧只做字段、长度、会话、轮次和目标位检查，不计算任何摘要或 HMAC。
 * @version 0.1.0
 * @date 2026-12-23
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版，实现 HMAC 认证输入和紧凑广播验签。
 * 2026-12-23 移除 HMAC 标签，保留业务头、计划、录波解析和编码。
 */
#include "business_frame.h"

#include <string.h>

enum {
    VERSION = 1U,
    SLE_PLAN = 0x11U,
    SLE_RECORD = 0x12U,
    PLAN_PREFIX = 8U,
    PLAN_EXTENDED_PREFIX = 12U,
    RECORD_PREFIX = 32U,
    MODE_UPLOAD = 2U,
    NODE_MASK = 7U,
    NODE_MAX = 3U,
    EVENT_NS_LIMIT = 1000000000U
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

/** @brief 核对紧凑帧使用的会话和本机节点。 @param[in] context 解析上下文。 @return 可解析时为 true。 */
static bool valid_context(const business_context_t *context)
{
    return context != NULL && context->session != 0U &&
           context->node >= 1U && context->node <= NODE_MAX;
}

/** @brief 解析业务头和正文长度，不把任何标签当作文本或认证字段。 */
bool business_message_parse(const uint8_t *bytes, size_t length, business_message_t *message)
{
    if (bytes == NULL || message == NULL || length < BUSINESS_MESSAGE_HEADER ||
        length > BUSINESS_MESSAGE_MAX || bytes[0] != VERSION) {
        return false;
    }

    uint16_t body_length = read_le16(bytes + 2);

    if (body_length != length - BUSINESS_MESSAGE_HEADER) {
        return false;
    }

    message->opcode = bytes[1];
    message->length = body_length;
    message->transaction = read_le32(bytes + 4);
    message->counter = read_le32(bytes + 8);
    message->body = bytes + BUSINESS_MESSAGE_HEADER;
    return true;
}

/** @brief 写入业务头和正文，不追加 MAC 标签。 */
bool business_message_encode(uint8_t opcode, uint32_t transaction, uint32_t counter,
                             const uint8_t *body, uint16_t body_length,
                             uint8_t *bytes, size_t capacity, size_t *out_length)
{
    enum { MAX_BODY = BUSINESS_MESSAGE_MAX - BUSINESS_MESSAGE_HEADER };
    size_t total = (size_t)BUSINESS_MESSAGE_HEADER + body_length;

    if (bytes == NULL || out_length == NULL || body_length > MAX_BODY ||
        (body_length != 0U && body == NULL) || capacity < total) {
        return false;
    }

    bytes[0] = VERSION;
    bytes[1] = opcode;
    write_le16(bytes + 2, body_length);
    write_le32(bytes + 4, transaction);
    write_le32(bytes + 8, counter);
    if (body_length != 0U) {
        memcpy(bytes + BUSINESS_MESSAGE_HEADER, body, body_length);
    }

    *out_length = total;
    return true;
}

/** @brief 解析计划字段，上传计划仅按目标位判断本机是否取得授权。 */
bool business_plan_parse(const business_context_t *context, const uint8_t *bytes,
                         size_t length, business_plan_t *plan)
{
    if (!valid_context(context) || bytes == NULL || plan == NULL ||
        (length != BUSINESS_PLAN_NORMAL_SIZE && length != BUSINESS_PLAN_UPLOAD_SIZE) ||
        bytes[0] != SLE_PLAN || read_le16(bytes + 1) != context->session ||
        read_le32(bytes + 3) != context->round || (bytes[7] >> 5) != 0U) {
        return false;
    }

    uint8_t mask = bytes[7] & NODE_MASK;
    uint8_t mode = bytes[7] >> 3;
    bool upload = mode == MODE_UPLOAD;
    bool one_target = mask != 0U && (mask & (mask - 1U)) == 0U;

    if (mode > MODE_UPLOAD || (mode == 0U && mask != 0U) ||
        (upload && (!one_target || length != BUSINESS_PLAN_UPLOAD_SIZE)) ||
        (!upload && length != BUSINESS_PLAN_NORMAL_SIZE)) {
        return false;
    }

    plan->mode = mode;
    plan->mask = mask;
    plan->lease_id = upload ? read_le32(bytes + PLAN_PREFIX) : 0U;
    plan->upload_authorized = upload && mask == (1U << (context->node - 1U));
    return true;
}

/** @brief 解析录波字段并检查本机目标位，录波不再携带逐节点标签。 */
bool business_record_parse(const business_context_t *context, const uint8_t *bytes,
                           size_t length, business_record_t *record)
{
    if (!valid_context(context) || bytes == NULL || record == NULL ||
        length != BUSINESS_RECORD_SIZE || bytes[0] != SLE_RECORD ||
        read_le16(bytes + 1) != context->session ||
        read_le32(bytes + 3) != context->round || (bytes[7] >> 4U) != 0U ||
        read_le32(bytes + 24U) >= EVENT_NS_LIMIT) {
        return false;
    }

    unsigned int target = 1U << (context->node - 1U);
    unsigned int mask = bytes[7] & NODE_MASK;

    if ((mask & target) == 0U) {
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
