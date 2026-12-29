/**
 * @file storage_codec.h
 * @brief 参数快照和双区存储共用的增量 IEEE CRC-32。
 * @details 内部函数无共享状态。字节区由调用者持有，仅在调用期间借用，无对齐要求。
 */
#ifndef STORAGE_CODEC_H
#define STORAGE_CODEC_H

#include <stddef.h>
#include <stdint.h>

/**
 * @brief 更新 IEEE CRC-32 状态。
 * @param[in] crc 未取反状态，初值 0xFFFFFFFF。
 * @param[in] data 借用的记录字节，长度非零时必须有效。
 * @param[in] length 本段字节数，可分段续算。
 * @return 更新后的未取反状态。
 */
static inline uint32_t storage_crc32_update(uint32_t crc, const uint8_t *data, size_t length)
{
    for (size_t i = 0U; i < length; ++i) {
        crc ^= data[i];
        for (unsigned int bit = 0U; bit < 8U; ++bit) {
            crc = (crc & 1U) != 0U ? ((crc >> 1U) ^ 0xEDB88320U) : (crc >> 1U);
        }
    }

    return crc;
}

#endif
