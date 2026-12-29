/**
 * @file h21e_wire.c
 * @brief 有界 UART/SLE 编解码
 * @details 仅此模块处理线格式字节序、UART 长度分帧和 CRC，通过 h21e_wire.h 提供接口。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "h21e_wire.h"
#include "j232_endian.h"

#include <string.h>

enum {
    WIRE_VERSION = 1,
    SLE_MAGIC    = 0x4482,
    SLE_DATA     = 1
};

/**
 * @brief 采用反向多项式逐位校验，避免在模组 RAM 中附加查找表。
 * @param[in] data 待校验字节区。
 * @param[in] length CRC 覆盖的字节数。
 * @return 初值和输出均按标准取反后的 CRC。
 */
uint32_t h21e_crc32c(const uint8_t *data, size_t length)
{
    uint32_t crc              = UINT32_MAX;
    const uint32_t polynomial = 0x82F63B78U;

    for (size_t i = 0; i < length; ++i) {
        crc ^= data[i];
        for (unsigned int j = 0; j < 8U; ++j) {
            uint32_t mask = 0U - (crc & 1U);

            crc = (crc >> 1) ^ (mask & polynomial);
        }
    }

    return ~crc;
}

/**
 * @brief 组装与宿主字节序无关的裸帧，附加 CRC32C。
 * @param[in] record UART 业务记录。
 * @param[out] frame 调用者提供的最大长度帧缓冲。
 * @return 裸帧长度，输入超限为 0。
 */
size_t h21e_encode_uart(const h21e_record_t *record, uint8_t *frame)
{
    if (record == NULL || frame == NULL || record->length > H21E_UART_PAYLOAD_MAX) {
        return 0U;
    }

    const size_t covered = H21E_UART_HEADER + record->length;
    frame[0]             = WIRE_VERSION;
    frame[1]             = record->type;
    j232_write_le32(frame + 2, record->token);
    j232_write_le16(frame + 6, record->length);
    memcpy(frame + H21E_UART_HEADER, record->payload, record->length);
    j232_write_le32(frame + covered, h21e_crc32c(frame, covered));
    return covered + H21E_CRC_SIZE;
}

/**
 * @brief 使用独立的 UART 版本字节生成一次异步 BOOT 报告。
 * @param[out] record 应在串口可用后主动发送。
 */
void h21e_make_boot(h21e_record_t *record)
{
    if (record == NULL) {
        return;
    }
    record->type       = H21E_BOOT;
    record->token      = 0U;
    record->length     = 1U;
    record->payload[0] = WIRE_VERSION;
}

/**
 * @brief 统一两个角色的同步提交结果，避免把 SDK 受理误报为链路完成。
 * @param[out] record 返回串口的应答。
 * @param[in] token 对应 UART 请求。
 * @param[in] outcome 区分无分段提交、部分提交和全部提交。
 */
void h21e_make_tx_result(h21e_record_t *record, uint32_t token, h21e_send_outcome_t outcome)
{
    if (record == NULL) {
        return;
    }
    record->type       = H21E_TX_RESULT;
    record->token      = token;
    record->length     = 2U;
    record->payload[0] = (uint8_t)(outcome != H21E_SEND_ACCEPTED);
    record->payload[1] = outcome == H21E_SEND_REJECTED ? H21E_TX_LOCAL : H21E_TX_SUBMITTED;
}

/**
 * @brief 组装 Server 广播诊断记录。
 * @param[out] record 输出记录，令牌为零。
 * @param[in] info 非空诊断快照。
 */
void h21e_make_radio_info(h21e_record_t *record, const h21e_radio_info_t *info)
{
    if (record == NULL || info == NULL) {
        return;
    }

    record->type       = H21E_RADIO_INFO;
    record->token      = 0U;
    record->length     = H21E_RADIO_INFO_LEN;
    record->payload[0] = info->flags;
    record->payload[1] = info->fail_stage;
    record->payload[2] = 0U;
    record->payload[3] = 0U;
    j232_write_le32(record->payload + 4U, info->attempts);
    j232_write_le32(record->payload + 8U, info->ok);
    j232_write_le32(record->payload + 12U, info->fail);
    j232_write_le32(record->payload + 16U, info->last_status);
    j232_write_le32(record->payload + 20U, info->write_calls);
    j232_write_le32(record->payload + 24U, info->write_accepts);
    j232_write_le32(record->payload + 28U, info->write_last_status);
    j232_write_le32(record->payload + 32U, info->pair_status);
    j232_write_le32(record->payload + 36U, info->auth_status);
    j232_write_le16(record->payload + 40U, info->property_handle);
    j232_write_le16(record->payload + 42U, info->descriptor_handle);
    j232_write_le16(record->payload + 44U, info->write_handle);
    j232_write_le16(record->payload + 46U, info->write_length);
    record->payload[48] = info->write_type;
    record->payload[49] = info->access;
    record->payload[50] = info->subscribed;
    record->payload[51] = info->auth_algo;
    record->payload[52] = info->auth_bond;
    record->payload[53] = info->auth_integrity;
    record->payload[54] = info->pair_events;
    record->payload[55] = info->auth_events;
    j232_write_le32(record->payload + 56U, info->sec_status);
    j232_write_le32(record->payload + 60U, info->clear_status);
    memcpy(record->payload + 64U, info->build_id, 32U);
}

/**
 * @brief 校验并解析 Server 广播诊断记录。
 * @param[in] record 收到的 H21E UART 记录。
 * @param[out] info 非空解析结果；失败时不修改。
 * @return 类型、长度和令牌匹配时为 true。
 */
bool h21e_parse_radio_info(const h21e_record_t *record, h21e_radio_info_t *info)
{
    if (record == NULL || info == NULL || record->type != H21E_RADIO_INFO ||
        record->token != 0U || record->length != H21E_RADIO_INFO_LEN) {
        return false;
    }

    info->flags             = record->payload[0];
    info->fail_stage        = record->payload[1];
    info->reserved          = 0U;
    info->attempts          = j232_read_le32(record->payload + 4U);
    info->ok                = j232_read_le32(record->payload + 8U);
    info->fail              = j232_read_le32(record->payload + 12U);
    info->last_status       = j232_read_le32(record->payload + 16U);
    info->write_calls       = j232_read_le32(record->payload + 20U);
    info->write_accepts     = j232_read_le32(record->payload + 24U);
    info->write_last_status = j232_read_le32(record->payload + 28U);
    info->pair_status       = j232_read_le32(record->payload + 32U);
    info->auth_status       = j232_read_le32(record->payload + 36U);
    info->property_handle   = j232_read_le16(record->payload + 40U);
    info->descriptor_handle = j232_read_le16(record->payload + 42U);
    info->write_handle      = j232_read_le16(record->payload + 44U);
    info->write_length      = j232_read_le16(record->payload + 46U);
    info->write_type        = record->payload[48];
    info->access            = record->payload[49];
    info->subscribed        = record->payload[50];
    info->auth_algo         = record->payload[51];
    info->auth_bond         = record->payload[52];
    info->auth_integrity    = record->payload[53];
    info->pair_events       = record->payload[54];
    info->auth_events       = record->payload[55];
    info->sec_status        = j232_read_le32(record->payload + 56U);
    info->clear_status      = j232_read_le32(record->payload + 60U);
    memcpy(info->build_id, record->payload + 64U, 32U);
    info->build_id[31] = '\0';
    return true;
}

/**
 * @brief 从裸帧接收缓冲开头丢弃若干字节。
 * @param[in,out] receiver 接收状态。
 * @param[in] count 丢弃字节数。
 */
static void raw_drop(h21e_uart_rx_t *receiver, size_t count)
{
    if (count >= receiver->length) {
        receiver->length = 0U;
        return;
    }

    memmove(receiver->bytes, receiver->bytes + count, receiver->length - count);
    receiver->length -= count;
}

/**
 * @brief 按长度字段和 CRC32C 从 UART 字节流中扫描并提取裸帧。
 * @param[in,out] receiver 累积的字节流。
 * @param[out] record 提取出的合法记录。
 * @return 找到并消费一条完整记录时为 true。
 * @note 起始字节错误时逐字节后移，直到长度和 CRC 同时匹配。
 */
static bool raw_receive(h21e_uart_rx_t *receiver, h21e_record_t *record)
{
    while (receiver->length >= H21E_UART_HEADER + H21E_CRC_SIZE) {
        if (receiver->bytes[0] != WIRE_VERSION) {
            raw_drop(receiver, 1U);
            continue;
        }

        uint16_t length = j232_read_le16(receiver->bytes + 6);

        if (length > H21E_UART_PAYLOAD_MAX) {
            raw_drop(receiver, 1U);
            continue;
        }

        size_t covered = H21E_UART_HEADER + length;
        size_t total   = covered + H21E_CRC_SIZE;

        if (receiver->length < total) {
            return false;
        }

        if (j232_read_le32(receiver->bytes + covered) != h21e_crc32c(receiver->bytes, covered)) {
            raw_drop(receiver, 1U);
            continue;
        }

        record->type   = receiver->bytes[1];
        record->token  = j232_read_le32(receiver->bytes + 2);
        record->length = length;
        memcpy(record->payload, receiver->bytes + H21E_UART_HEADER, length);
        raw_drop(receiver, total);
        return true;
    }

    return false;
}

/**
 * @brief 按帧头、长度和 CRC32C 扫描裸帧，即使前一帧损坏也可继续接收。
 * @param[in,out] receiver 接收机状态。
 * @param[in] byte DMA 字节流中的下一字节。
 * @param[out] record 经过校验的输出记录。
 * @return 本字节闭合有效帧时返回 true。
 */
bool h21e_receive_uart(h21e_uart_rx_t *receiver, uint8_t byte, h21e_record_t *record)
{
    if (receiver == NULL || record == NULL) {
        return false;
    }
    if (receiver->length >= sizeof(receiver->bytes)) {
        /* 完整的最大帧会在上个字节到达时被处理，越界游标只能丢弃重建。 */
        receiver->length = 0U;
    }
    receiver->bytes[receiver->length] = byte;
    ++receiver->length;
    return raw_receive(receiver, record);
}

/** @brief 清空未收齐的 UART 残段，下一帧重新按头、长度和 CRC 扫描。 @param[in,out] receiver 串口接收状态。 */
void h21e_uart_gap(h21e_uart_rx_t *receiver)
{
    if (receiver != NULL) {
        receiver->length = 0U;
    }
}

/** @brief 先校验 offset，再以减法校验边界。 @param[in] segment 分段视图。 @return 字段范围是否有效。 */
bool h21e_segment_valid(const h21e_segment_t *segment)
{
    return segment != NULL && segment->data != NULL &&
           segment->total >= H21E_BUSINESS_MIN && segment->total <= H21E_BUSINESS_MAX &&
           segment->offset < segment->total && segment->length != 0U &&
           segment->length <= segment->total - segment->offset;
}

/**
 * @brief 逐字段编码 SSAP 头，CRC 覆盖实际数据，避免发送尾部填充。
 * @param[in] segment 待编码的分段。
 * @param[out] frame SDK 值缓冲。
 * @param[in] capacity 允许写入的字节数。
 * @return 编码后字节数，参数超限为 0。
 */
size_t h21e_encode_segment(const h21e_segment_t *segment, uint8_t *frame, size_t capacity)
{
    if (frame == NULL || !h21e_segment_valid(segment)) {
        return 0U;
    }
    const size_t covered = H21E_SLE_HEADER + segment->length;
    if (covered + H21E_CRC_SIZE > capacity) {
        return 0U;
    }

    j232_write_le16(frame, SLE_MAGIC);
    frame[2] = WIRE_VERSION;
    frame[3] = SLE_DATA;
    j232_write_le16(frame + 4, segment->session);
    frame[6] = segment->source;
    frame[7] = segment->destination;
    j232_write_le16(frame + 8, segment->message_id);
    j232_write_le16(frame + 10, segment->total);
    j232_write_le16(frame + 12, segment->offset);
    j232_write_le16(frame + 14, segment->length);
    memcpy(frame + H21E_SLE_HEADER, segment->data, segment->length);
    j232_write_le32(frame + covered, h21e_crc32c(frame, covered));
    return covered + H21E_CRC_SIZE;
}

/**
 * @brief 校验完整 SSAP 帧再发布借用的正文指针，供重组模块立即消费。
 * @param[in] frame SDK 提供的值缓冲。
 * @param[in] length 值缓冲实际长度。
 * @param[out] segment 接收已校验的描述符。
 * @return 校验全部通过时为 true。
 */
bool h21e_decode_segment(const uint8_t *frame, size_t length, h21e_segment_t *segment)
{
    if (frame == NULL || segment == NULL || length < H21E_SLE_HEADER + H21E_CRC_SIZE ||
        j232_read_le16(frame) != SLE_MAGIC || frame[2] != WIRE_VERSION || frame[3] != SLE_DATA) {
        return false;
    }

    h21e_segment_t candidate = {
        .session     = j232_read_le16(frame + 4),
        .source      = frame[6],
        .destination = frame[7],
        .message_id  = j232_read_le16(frame + 8),
        .total       = j232_read_le16(frame + 10),
        .offset      = j232_read_le16(frame + 12),
        .length      = j232_read_le16(frame + 14),
        .data        = frame + H21E_SLE_HEADER};
    size_t covered = H21E_SLE_HEADER + candidate.length;

    if (!h21e_segment_valid(&candidate) || covered + H21E_CRC_SIZE != length ||
        j232_read_le32(frame + covered) != h21e_crc32c(frame, covered)) {
        return false;
    }

    *segment = candidate;
    return true;
}
