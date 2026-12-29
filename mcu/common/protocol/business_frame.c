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
#include "j232_endian.h"

#include <string.h>

enum {
    VERSION              = 1U,
    SLE_PLAN             = 0x11U,
    SLE_RECORD           = 0x12U,
    PLAN_PREFIX          = 8U,
    PLAN_EXTENDED_PREFIX = 12U,
    RECORD_PREFIX        = 32U,
    MODE_UPLOAD          = 2U,
    NODE_MASK            = 7U,
    NODE_MAX             = 3U,
    EVENT_NS_LIMIT       = 1000000000U
};

/** @brief 核对紧凑帧使用的会话和本机节点。 @param[in] context 解析上下文。 @return 可解析时为 true。 */
static bool valid_context(const business_context_t *context)
{
    return context != NULL && context->session != 0U &&
           context->node >= 1U && context->node <= NODE_MAX;
}

/**
 * @brief 解析业务头和正文长度，不把任何标签当作文本或认证字段。
 * @param[in] bytes 业务消息首地址，调用期间有效。
 * @param[in] length 业务消息字节数。
 * @param[out] message 格式合法时写入；失败时保持原值。
 * @return 版本、长度和正文长度一致时为 true。
 */
bool business_message_parse(const uint8_t *bytes, size_t length, business_message_t *message)
{
    if (bytes == NULL || message == NULL || length < BUSINESS_MESSAGE_HEADER ||
        length > BUSINESS_MESSAGE_MAX || bytes[0] != VERSION) {
        return false;
    }

    uint16_t body_length = j232_read_le16(bytes + 2);

    if (body_length != length - BUSINESS_MESSAGE_HEADER) {
        return false;
    }

    message->opcode      = bytes[1];
    message->length      = body_length;
    message->transaction = j232_read_le32(bytes + 4);
    message->counter     = j232_read_le32(bytes + 8);
    message->body        = bytes + BUSINESS_MESSAGE_HEADER;
    return true;
}

/**
 * @brief 写入业务头和正文，不追加 MAC 标签。
 * @param[in] opcode 业务操作码。
 * @param[in] transaction 业务事务号。
 * @param[in] counter 本机递增计数器。
 * @param[in] body 业务正文，长度为零时可为空。
 * @param[in] body_length 正文字节数。
 * @param[out] bytes 输出缓冲。
 * @param[in] capacity 输出缓冲容量。
 * @param[out] out_length 成功时写入总长度。
 * @return 参数合法且容量足够时为 true；失败时不保证输出内容。
 */
bool business_message_encode(uint8_t opcode, uint32_t transaction, uint32_t counter,
                             const uint8_t *body, uint16_t body_length,
                             uint8_t *bytes, size_t capacity, size_t *out_length)
{
    enum {
        MAX_BODY = BUSINESS_MESSAGE_MAX - BUSINESS_MESSAGE_HEADER
    };
    size_t total = (size_t)BUSINESS_MESSAGE_HEADER + body_length;

    if (bytes == NULL || out_length == NULL || body_length > MAX_BODY ||
        (body_length != 0U && body == NULL) || capacity < total) {
        return false;
    }

    bytes[0] = VERSION;
    bytes[1] = opcode;
    j232_write_le16(bytes + 2, body_length);
    j232_write_le32(bytes + 4, transaction);
    j232_write_le32(bytes + 8, counter);
    if (body_length != 0U) {
        memcpy(bytes + BUSINESS_MESSAGE_HEADER, body, body_length);
    }

    *out_length = total;
    return true;
}

/**
 * @brief 解析计划字段，上传计划仅按目标位判断本机是否取得授权。
 * @param[in] context 当前会话、共同秒和本机节点。
 * @param[in] bytes COMPACT_RX 内从计划类型字节开始的原始广播。
 * @param[in] length 计划字节数，普通计划 8 字节、上传计划 12 字节。
 * @param[out] plan 格式合法时写入；失败时保持原值。
 * @return 会话、轮次、模式、目标位和长度均合法时为 true。
 */
bool business_plan_parse(const business_context_t *context, const uint8_t *bytes,
                         size_t length, business_plan_t *plan)
{
    if (!valid_context(context) || bytes == NULL || plan == NULL ||
        (length != BUSINESS_PLAN_NORMAL_SIZE && length != BUSINESS_PLAN_UPLOAD_SIZE) ||
        bytes[0] != SLE_PLAN || j232_read_le16(bytes + 1) != context->session ||
        j232_read_le32(bytes + 3) != context->round || (bytes[7] >> 5) != 0U) {
        return false;
    }

    uint8_t mask    = bytes[7] & NODE_MASK;
    uint8_t mode    = bytes[7] >> 3;
    bool upload     = mode == MODE_UPLOAD;
    bool one_target = mask != 0U && (mask & (mask - 1U)) == 0U;

    if (mode > MODE_UPLOAD || (mode == 0U && mask != 0U) ||
        (upload && (!one_target || length != BUSINESS_PLAN_UPLOAD_SIZE)) ||
        (!upload && length != BUSINESS_PLAN_NORMAL_SIZE)) {
        return false;
    }

    plan->mode              = mode;
    plan->mask              = mask;
    plan->lease_id          = upload ? j232_read_le32(bytes + PLAN_PREFIX) : 0U;
    plan->upload_authorized = upload && mask == (1U << (context->node - 1U));
    return true;
}

/**
 * @brief 解析录波字段并检查本机目标位，录波不再携带逐节点标签。
 * @param[in] context 当前会话、共同秒和本机节点。
 * @param[in] bytes COMPACT_RX 内从录波类型字节开始的原始广播。
 * @param[in] length 录波字节数，固定 32 字节。
 * @param[out] record 格式和目标位合法时写入；失败时保持原值。
 * @return 可进入事务台账时为 true。
 */
bool business_record_parse(const business_context_t *context, const uint8_t *bytes,
                           size_t length, business_record_t *record)
{
    if (!valid_context(context) || bytes == NULL || record == NULL ||
        length != BUSINESS_RECORD_SIZE || bytes[0] != SLE_RECORD ||
        j232_read_le16(bytes + 1) != context->session ||
        j232_read_le32(bytes + 3) != context->round || (bytes[7] >> 4U) != 0U ||
        j232_read_le32(bytes + 24U) >= EVENT_NS_LIMIT) {
        return false;
    }

    unsigned int target = 1U << (context->node - 1U);
    unsigned int mask   = bytes[7] & NODE_MASK;

    if ((mask & target) == 0U) {
        return false;
    }

    record->transaction = j232_read_le32(bytes + 8U);
    memcpy(record->body, bytes + 12U, 8U);
    j232_write_le16(record->body + 8U, context->time_domain);
    memcpy(record->body + 10U, bytes + 20U, 12U);
    record->body[22] = (bytes[7] >> 3U) & 1U;
    record->reserved = 0U;
    return true;
}
