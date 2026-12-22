/**
 * @file cmt_frame.c
 * @brief CMT2300A 分片和 CRC-16/IBM-3740
 * @details 保持固定空口帧尺寸，去除对编译器结构体填充和主机字节序的依赖。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "cmt_frame.h"

#include <string.h>

enum {
    FRAME_TYPE = 0xD0U,
    ADDRESS_GROUP = 255U,
    NODE_MAX = 3U,
    DATA_OFFSET = 10U,
    CRC_OFFSET = 58U,
    FRAGMENT_MAX = (CMT_MESSAGE_MAX + CMT_FRAGMENT_SIZE - 1U) / CMT_FRAGMENT_SIZE
};

/**
 * @brief 按 CCITT-FALSE 初值和多项式计算固定帧前 58 字节的校验。
 * @param[in] frame 至少含完整头部和补齐的数据区。
 * @return 可按低字节在前写入帧尾的 CRC。
 */
static uint16_t frame_crc(const uint8_t *frame)
{
    uint16_t crc = UINT16_MAX;
    const uint16_t polynomial = 0x1021U;

    for (unsigned int i = 0U; i < CRC_OFFSET; ++i) {
        crc ^= (uint16_t)((uint16_t)frame[i] << 8);
        for (unsigned int j = 0U; j < 8U; ++j) {
            uint16_t top = crc & 0x8000U;

            crc = (uint16_t)(crc << 1);
            if (top != 0U) {
                crc ^= polynomial;
            }
        }
    }

    return crc;
}

/** @brief 检查 CMT 业务地址及两种计数器的保留值。 @param[in] address 帧地址头。 @return 是否有效。 */
static bool valid_address(const cmt_address_t *address)
{
    return address->source <= NODE_MAX && address->session != 0U &&
           address->message_id != 0U &&
           (address->destination <= NODE_MAX || address->destination == ADDRESS_GROUP);
}

/** @brief 把半字拆成低、高两个字节。 @param[out] dst 两字节空间。 @param[in] value 字段值。 */
static void write_le16(uint8_t *dst, uint16_t value)
{
    dst[0] = (uint8_t)value;
    dst[1] = (uint8_t)(value >> 8);
}

/** @brief 读取可能未对齐的小端半字。 @param[in] src 两字节空间。 @return 字段值。 */
static uint16_t read_le16(const uint8_t *src)
{
    return (uint16_t)(src[0] | ((uint16_t)src[1] << 8));
}

/**
 * @brief 由总长推导分片数和末片长度，补零后再计算 CRC。
 * @param[in] address 无线帧身份。
 * @param[in] message 完整通用消息。
 * @param[in] length 消息字节数。
 * @param[in] index 所需分片序号。
 * @param[out] frame 定长无线帧。
 * @return 合法分片生成成功时为 true。
 */
bool cmt_encode_frame(const cmt_address_t *address, const uint8_t *message,
                      uint16_t length, uint8_t index, uint8_t frame[CMT_FRAME_SIZE])
{
    unsigned int count = (length + CMT_FRAGMENT_SIZE - 1U) / CMT_FRAGMENT_SIZE;

    if (!valid_address(address) || length < CMT_MESSAGE_MIN ||
        length > CMT_MESSAGE_MAX || index >= count) {
        return false;
    }

    unsigned int offset = index * CMT_FRAGMENT_SIZE;
    unsigned int available = length - offset;
    unsigned int amount = available < CMT_FRAGMENT_SIZE ? available : CMT_FRAGMENT_SIZE;

    frame[0] = FRAME_TYPE;
    frame[1] = address->source;
    frame[2] = address->destination;
    write_le16(frame + 3, address->session);
    write_le16(frame + 5, address->message_id);
    frame[7] = index;
    frame[8] = (uint8_t)count;
    frame[9] = (uint8_t)amount;
    memset(frame + DATA_OFFSET, 0, CMT_FRAGMENT_SIZE);
    memcpy(frame + DATA_OFFSET, message + offset, amount);
    write_le16(frame + CRC_OFFSET, frame_crc(frame));
    return true;
}

/**
 * @brief 验证分片长度和分片数能够组成合法的通用消息。
 * @param[in] index 分片序号。
 * @param[in] count 总片数。
 * @param[in] length 本片正文。
 * @return 非尾片为满片，尾片须满足通用消息边界。
 */
static bool valid_size(uint8_t index, uint8_t count, uint8_t length)
{
    if (count == 0U || count > FRAGMENT_MAX || index >= count ||
        length == 0U || length > CMT_FRAGMENT_SIZE) {
        return false;
    }

    if (index + 1U < count) {
        return length == CMT_FRAGMENT_SIZE;
    }

    unsigned int total = index * CMT_FRAGMENT_SIZE + length;

    return total >= CMT_MESSAGE_MIN && total <= CMT_MESSAGE_MAX;
}

/**
 * @brief 对照格式验证尾部零填充，只向调用者发布校验通过的分段。
 * @param[in] frame 无线接收缓冲中的完整定长帧。
 * @param[out] fragment 解析后的身份、序号及有效字节。
 * @return 帧可进入重组时为 true。
 */
bool cmt_decode_frame(const uint8_t frame[CMT_FRAME_SIZE], cmt_fragment_t *fragment)
{
    cmt_address_t address = {
        .source = frame[1],
        .destination = frame[2],
        .session = read_le16(frame + 3),
        .message_id = read_le16(frame + 5)
    };
    uint8_t index = frame[7];
    uint8_t count = frame[8];
    uint8_t length = frame[9];

    if (frame[0] != FRAME_TYPE || !valid_address(&address) || !valid_size(index, count, length) ||
        read_le16(frame + CRC_OFFSET) != frame_crc(frame)) {
        return false;
    }

    for (unsigned int i = length; i < CMT_FRAGMENT_SIZE; ++i) {
        if (frame[DATA_OFFSET + i] != 0U) {
            return false;
        }
    }

    fragment->address = address;
    fragment->index = index;
    fragment->count = count;
    fragment->length = length;
    fragment->reserved = 0U;
    memset(fragment->data, 0, sizeof(fragment->data));
    memcpy(fragment->data, frame + DATA_OFFSET, length);
    return true;
}
