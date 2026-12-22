/**
 * @file h21e_link.c
 * @brief H21E 连接分段及重组
 * @details 基于 h21e_wire，保持 SSAP 传输结果和业务持久确认的层次。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "h21e_link.h"

#include <string.h>

enum {
    ASSEMBLY_TIMEOUT_US = 1000000U
};

/** @brief 读取 UART 小端字段。 @param[in] bytes 指向两个有效字节。 @return 小端值。 */
static uint16_t read_le16(const uint8_t *bytes)
{
    return (uint16_t)(bytes[0] | ((uint16_t)bytes[1] << 8));
}

/** @brief 生成 DATA_RX 小端字段。 @param[out] bytes 指向两字节空间。 @param[in] value 字段值。 */
static void write_le16(uint8_t *bytes, uint16_t value)
{
    bytes[0] = (uint8_t)value;
    bytes[1] = (uint8_t)(value >> 8);
}

/**
 * @brief 每段使用剩余长度和 MTU 中较小的值，遇 SDK 拒绝立即停止提交。
 * @param[in] sender 当前连接的发送能力。
 * @param[in] record 经角色检查的完整 UART 记录。
 * @return 按已成功提交的分段数量报告终态。
 */
h21e_send_outcome_t h21e_submit_record(const h21e_sender_t *sender, const h21e_record_t *record)
{
    uint8_t frame[H21E_SLE_FRAME_MAX];
    const uint8_t *payload = record->payload;

    if (record->type != H21E_DATA_TX || record->length < H21E_TX_HEADER ||
        sender->max_value <= H21E_SLE_HEADER + H21E_CRC_SIZE) {
        return H21E_SEND_REJECTED;
    }

    h21e_segment_t segment = {
        .session = read_le16(payload + 4),
        .source = payload[6],
        .destination = payload[7],
        .message_id = read_le16(payload + 8),
        .total = read_le16(payload + 10)
    };
    size_t max_data = sender->max_value - H21E_SLE_HEADER - H21E_CRC_SIZE;

    if (segment.total < H21E_BUSINESS_MIN || segment.total > H21E_BUSINESS_MAX ||
        record->length != H21E_TX_HEADER + segment.total) {
        return H21E_SEND_REJECTED;
    }

    while (segment.offset < segment.total) {
        size_t remaining = segment.total - segment.offset;

        segment.length = (uint16_t)(remaining < max_data ? remaining : max_data);
        segment.data = payload + H21E_TX_HEADER + segment.offset;
        size_t length = h21e_encode_segment(&segment, frame, sizeof(frame));

        if (length == 0U || !sender->submit(sender->context, frame, length)) {
            return segment.offset == 0U ? H21E_SEND_REJECTED : H21E_SEND_PARTIAL;
        }

        segment.offset += segment.length;
    }

    return H21E_SEND_ACCEPTED;
}

/**
 * @brief 写入新消息的身份，位图清零使数据区旧内容不可见。
 * @param[in,out] assembly 当前连接的重组槽。
 * @param[in] segment 新消息任意一段。
 * @param[in] now_us 单调计时，重组期限从第一段算起。
 */
static void start_assembly(h21e_assembly_t *assembly, const h21e_segment_t *segment, uint32_t now_us)
{
    memset(assembly->received, 0, sizeof(assembly->received));
    assembly->expires = now_us + ASSEMBLY_TIMEOUT_US;
    assembly->count = 0U;
    assembly->complete = false;
    assembly->total = segment->total;
    assembly->source = segment->source;
    assembly->destination = segment->destination;
    assembly->session = segment->session;
    assembly->message_id = segment->message_id;
}

/**
 * @brief 合并分段字节，已收字节必须与之前内容一致。
 * @param[in,out] assembly 当前消息缓冲和位图。
 * @param[in] segment 已验证且身份匹配的分段。
 * @return 发现冲突为 false，调用者须作废当前消息。
 */
static bool merge_segment(h21e_assembly_t *assembly, const h21e_segment_t *segment)
{
    for (uint16_t i = 0; i < segment->length; ++i) {
        size_t index = segment->offset + i;
        uint8_t mask = (uint8_t)(1U << (index % 8U));
        uint8_t *map = &assembly->received[index / 8U];

        if ((*map & mask) == 0U) {
            *map |= mask;
            assembly->data[index] = segment->data[i];
            ++assembly->count;
        } else if (assembly->data[index] != segment->data[i]) {
            return false;
        } else {
            /* 相同内容的重传不增加收齐计数。 */
        }
    }

    return true;
}

/**
 * @brief 把重组结果装入异步 DATA_RX，并保留传输层原身份。
 * @param[in] assembly 已完整的消息。
 * @param[out] record 准备交付串口的记录。
 */
static void assemble_rx(const h21e_assembly_t *assembly, h21e_record_t *record)
{
    record->type = H21E_DATA_RX;
    record->token = 0U;
    record->length = H21E_RX_HEADER + assembly->total;
    write_le16(record->payload, assembly->session);
    record->payload[2] = assembly->source;
    record->payload[3] = assembly->destination;
    write_le16(record->payload + 4, assembly->message_id);
    write_le16(record->payload + 6, assembly->total);
    memcpy(record->payload + H21E_RX_HEADER, assembly->data, assembly->total);
}

/**
 * @brief 每连接保留一个重组槽，收齐后立即交付，并短期抑制传输层重复。
 * @param[in,out] assembly 当前连接的专用状态。
 * @param[in] segment 解析后的 SLE 分段。
 * @param[in] now_us 当前时间，用于限制未完成消息占用槽的时间。
 * @param[out] record 接收完整记录。
 * @return 当前调用产生新记录时为 true。
 */
bool h21e_reassemble(h21e_assembly_t *assembly, const h21e_segment_t *segment,
                     uint32_t now_us, h21e_record_t *record)
{
    bool match = assembly->session == segment->session &&
                 assembly->message_id == segment->message_id &&
                 assembly->source == segment->source &&
                 assembly->destination == segment->destination;

    if (assembly->total == 0U || (uint32_t)(now_us - assembly->expires) < 0x80000000U ||
        (assembly->complete && !match)) {
        start_assembly(assembly, segment, now_us);
    } else if (!match || assembly->complete) {
        return false;
    } else if (assembly->total != segment->total) {
        assembly->total = 0U;
        return false;
    } else {
        /* 继续合并当前消息。 */
    }

    if (!merge_segment(assembly, segment)) {
        assembly->total = 0U;
        return false;
    }

    if (assembly->count != assembly->total) {
        return false;
    }

    assembly->complete = true;
    assemble_rx(assembly, record);
    return true;
}
