/**
 * @file j232_endian.h
 * @brief MCU、星闪和持久化格式共用的小端字段读写。
 * @details 只按字节访问。调用方先检查长度，非空缓冲仅在调用期间借用。
 */
#ifndef J232_ENDIAN_H
#define J232_ENDIAN_H

#include <stdint.h>

/** @brief 从可能未对齐的字节区读取小端 16 位值。 @param[in] src 至少两字节。 @return 还原的值。 */
static inline uint16_t j232_read_le16(const uint8_t *src)
{
    return (uint16_t)(src[0] | ((uint16_t)src[1] << 8));
}

/** @brief 两个小端半字拼成 32 位值。 @param[in] src 至少四字节。 @return 还原的值。 */
static inline uint32_t j232_read_le32(const uint8_t *src)
{
    return j232_read_le16(src) | ((uint32_t)j232_read_le16(src + 2) << 16);
}

/** @brief 把小端半字写入可未对齐的输出区。 @param[out] dst 至少两字节。 @param[in] value 待编码值。 */
static inline void j232_write_le16(uint8_t *dst, uint16_t value)
{
    dst[0] = (uint8_t)value;
    dst[1] = (uint8_t)(value >> 8);
}

/** @brief 逐半字保存小端 32 位值。 @param[out] dst 至少四字节。 @param[in] value 待编码值。 */
static inline void j232_write_le32(uint8_t *dst, uint32_t value)
{
    j232_write_le16(dst, (uint16_t)value);
    j232_write_le16(dst + 2, (uint16_t)(value >> 16));
}

#endif
