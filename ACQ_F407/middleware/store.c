/**
 * @file store.c
 * @brief 双元数据区事务存储实现
 * @details 记录头 32 字节，正文顺序写入非活动区，提交时最后写头。CRC 覆盖头部
 *          前 24 字节和全部正文，恢复时按代选择最高有效记录。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "store.h"

#include <string.h>

/** @brief 记录格式常量。 */
enum {
    STORE_HEADER_BYTES = 32U,     /**< 记录头固定长度。 */
    STORE_VERSION = 1U,           /**< 记录格式版本。 */
    STORE_CRC_OFFSET = 24U,       /**< CRC 字段偏移。 */
    STORE_MARKER_OFFSET = 28U,    /**< 提交标记偏移。 */
    STORE_CRC_PREFIX_BYTES = 24U, /**< CRC 覆盖的头部前缀长度。 */
    STORE_CRC_CHUNK = 64U         /**< 计算 CRC 时的读取块大小。 */
};

static const uint32_t STORE_MAGIC = 0x53544F52U;  /**< "STOR"。 */
static const uint32_t STORE_MARKER = 0x434D4954U; /**< "CMIT"。 */

/** @brief 读取小端 32 位。 @param[in] bytes 四字节。 @return 字段值。 */
static uint32_t read_le32(const uint8_t *bytes)
{
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8U) |
           ((uint32_t)bytes[2] << 16U) | ((uint32_t)bytes[3] << 24U);
}

/** @brief 读取小端 16 位。 @param[in] bytes 两字节。 @return 字段值。 */
static uint16_t read_le16(const uint8_t *bytes)
{
    return (uint16_t)((uint16_t)bytes[0] | ((uint16_t)bytes[1] << 8U));
}

/** @brief 读取小端 64 位。 @param[in] bytes 八字节。 @return 字段值。 */
static uint64_t read_le64(const uint8_t *bytes)
{
    uint64_t value = 0U;

    for (unsigned int i = 0U; i < 8U; ++i) {
        value |= (uint64_t)bytes[i] << (i * 8U);
    }

    return value;
}

/** @brief 写入小端 16 位。 @param[out] bytes 两字节容量。 @param[in] value 字段值。 */
static void write_le16(uint8_t *bytes, uint16_t value)
{
    bytes[0] = (uint8_t)value;
    bytes[1] = (uint8_t)(value >> 8U);
}

/** @brief 写入小端 32 位。 @param[out] bytes 四字节容量。 @param[in] value 字段值。 */
static void write_le32(uint8_t *bytes, uint32_t value)
{
    for (unsigned int i = 0U; i < 4U; ++i) {
        bytes[i] = (uint8_t)(value >> (i * 8U));
    }
}

/** @brief 写入小端 64 位。 @param[out] bytes 八字节容量。 @param[in] value 字段值。 */
static void write_le64(uint8_t *bytes, uint64_t value)
{
    for (unsigned int i = 0U; i < 8U; ++i) {
        bytes[i] = (uint8_t)(value >> (i * 8U));
    }
}

/**
 * @brief 返回 Meta 区的分区编号。
 * @param[in] bank 0 为 Meta A，1 为 Meta B。
 * @return 分区编号。
 */
static uint8_t bank_part(uint8_t bank)
{
    return bank == 0U ? (uint8_t)FLASH_PART_META_A : (uint8_t)FLASH_PART_META_B;
}

/**
 * @brief 查询指定 Meta 区的几何。
 * @param[in] store 存储对象。
 * @param[in] bank 区号。
 * @param[out] area 分区。
 * @return flash_area_get() 的结果。
 */
static status_t bank_area(store_t *store, uint8_t bank, flash_area_t *area)
{
    return flash_area_get(store->map, bank_part(bank), area);
}

/**
 * @brief 从 Meta 区读取字节。
 * @param[in] store 存储对象。
 * @param[in] bank 区号。
 * @param[in] offset 区内偏移。
 * @param[out] out 输出区。
 * @param[in] length 字节数。
 * @return OK、EINVAL 或 EIO。
 */
static status_t bank_read(store_t *store, uint8_t bank, uint32_t offset,
                          void *out, uint32_t length)
{
    uint32_t op = 0U;
    status_t status = flash_area_submit(store->map, &(flash_area_req_t) {
        .part = bank_part(bank), .offset = offset, .length = length,
        .operation = FLASH_OP_READ, .read_data = out
    }, &op);

    return status;
}

/**
 * @brief 向 Meta 区写入字节。
 * @param[in] store 存储对象。
 * @param[in] bank 区号。
 * @param[in] offset 区内偏移。
 * @param[in] data 输入区。
 * @param[in] length 字节数。
 * @return OK、EINVAL 或 EIO。
 */
static status_t bank_write(store_t *store, uint8_t bank, uint32_t offset,
                           const void *data, uint32_t length)
{
    uint32_t op = 0U;
    status_t status = flash_area_submit(store->map, &(flash_area_req_t) {
        .part = bank_part(bank), .offset = offset, .length = length,
        .operation = FLASH_OP_WRITE, .write_data = data
    }, &op);

    return status;
}

/**
 * @brief 擦除整个 Meta 区。
 * @param[in] store 存储对象。
 * @param[in] bank 区号。
 * @return OK、EINVAL 或 EIO。
 */
static status_t bank_erase(store_t *store, uint8_t bank)
{
    flash_area_t area = { 0 };

    if (bank_area(store, bank, &area) != OK) {
        return EINVAL;
    }

    uint32_t op = 0U;
    status_t status = flash_area_submit(store->map, &(flash_area_req_t) {
        .part = bank_part(bank), .offset = 0U, .length = area.length,
        .operation = FLASH_OP_ERASE
    }, &op);

    return status;
}

/**
 * @brief 更新 CRC-32 状态。
 * @param[in] crc 当前状态，初值 0xFFFFFFFF。
 * @param[in] data 输入字节。
 * @param[in] length 字节数。
 * @return 更新后的未取反状态。
 */
static uint32_t crc32_update(uint32_t crc, const uint8_t *data, size_t length)
{
    for (size_t i = 0U; i < length; ++i) {
        crc ^= data[i];
        for (unsigned int bit = 0U; bit < 8U; ++bit) {
            crc = (crc & 1U) != 0U ? ((crc >> 1U) ^ 0xEDB88320U) : (crc >> 1U);
        }
    }

    return crc;
}

/**
 * @brief 计算记录头前缀加正文的 CRC-32。
 * @param[in] store 存储对象。
 * @param[in] bank 区号。
 * @param[in] header 已填写的 32 字节记录头，CRC 覆盖前 24 字节。
 * @param[in] length 正文长度。
 * @param[out] out_crc 结果。
 * @return 读取介质成功时为 true。
 */
static bool record_crc(store_t *store, uint8_t bank, const uint8_t *header,
                       uint32_t length, uint32_t *out_crc)
{
    uint32_t crc = crc32_update(UINT32_C(0xFFFFFFFF), header, STORE_CRC_PREFIX_BYTES);
    uint32_t offset = 0U;
    uint8_t chunk[STORE_CRC_CHUNK];

    while (offset < length) {
        uint32_t bytes = length - offset;

        if (bytes > STORE_CRC_CHUNK) {
            bytes = STORE_CRC_CHUNK;
        }

        if (bank_read(store, bank, STORE_HEADER_BYTES + offset, chunk, bytes) != OK) {
            return false;
        }

        crc = crc32_update(crc, chunk, bytes);
        offset += bytes;
    }

    *out_crc = crc ^ UINT32_C(0xFFFFFFFF);
    return true;
}

/**
 * @brief 读取并校验一个 Meta 区的记录头。
 * @param[in] store 存储对象。
 * @param[in] bank 区号。
 * @param[out] header 成功时返回记录头。
 * @param[out] length 正文长度。
 * @param[out] generation 记录代。
 * @retval OK 魔数、提交标记、长度和 CRC 均有效。
 * @retval EAGAIN 没有有效记录。
 * @retval EIO 介质读取失败。
 * @retval EINVAL 分区或长度非法。
 */
static status_t read_valid_header(store_t *store, uint8_t bank, uint8_t *header,
                                  uint32_t *length, uint32_t *generation)
{
    flash_area_t area = { 0 };

    if (bank_area(store, bank, &area) != OK) {
        return EINVAL;
    }

    if (bank_read(store, bank, 0U, header, STORE_HEADER_BYTES) != OK) {
        return EIO;
    }

    if (read_le32(header) != STORE_MAGIC ||
        header[5] != (uint8_t)STORE_VERSION ||
        read_le16(header + 6U) != STORE_HEADER_BYTES ||
        read_le32(header + STORE_MARKER_OFFSET) != STORE_MARKER) {
        return EAGAIN;
    }

    uint32_t record_length = read_le32(header + 16U);
    uint32_t generation_value = read_le32(header + 20U);

    if (record_length > area.length - STORE_HEADER_BYTES || generation_value == 0U) {
        return EAGAIN;
    }

    uint32_t computed = 0U;

    if (!record_crc(store, bank, header, record_length, &computed)) {
        return EIO;
    }

    if (computed != read_le32(header + STORE_CRC_OFFSET)) {
        return EAGAIN;
    }

    *length = record_length;
    *generation = generation_value;
    return OK;
}

/**
 * @brief 初始化存储对象。
 * @param[out] store 存储对象。
 * @param[in] map 分区表。
 * @return OK 或 EINVAL。
 */
status_t store_init(store_t *store, flash_map_t *map)
{
    if (store == NULL || map == NULL) {
        return EINVAL;
    }

    memset(store, 0, sizeof(*store));
    store->map = map;
    store->state = STORE_STATE_IDLE;
    return OK;
}

/**
 * @brief 扫描 A/B 区并恢复最高代有效记录。
 * @param[in,out] store 存储对象。
 * @return OK、EAGAIN、EIO 或 EINVAL。
 */
status_t store_recover(store_t *store)
{
    if (store == NULL || store->map == NULL) {
        return EINVAL;
    }

    uint8_t header[STORE_HEADER_BYTES];
    uint32_t best_id = 0U;
    uint32_t best_length = 0U;
    uint8_t best_bank = 0U;
    uint8_t best_kind = 0U;
    uint64_t best_key = 0U;
    bool found = false;
    status_t read_status = EAGAIN;

    for (uint8_t bank = 0U; bank < 2U; ++bank) {
        uint32_t length = 0U;
        uint32_t generation = 0U;
        status_t status = read_valid_header(store, bank, header, &length, &generation);

        if (status == EINVAL) {
            return EINVAL;
        }

        if (status == EIO) {
            read_status = EIO;
            continue;
        }

        if (status == OK && (!found || generation > best_id)) {
            found = true;
            best_id = generation;
            best_length = length;
            best_bank = bank;
            best_kind = header[4];
            best_key = read_le64(header + 8U);
        }
    }

    store->active_valid = found;
    store->state = found ? STORE_STATE_COMMITTED : STORE_STATE_IDLE;

    if (found) {
        store->active_id = best_id;
        store->active_length = best_length;
        store->active_bank = best_bank;
        store->active_kind = best_kind;
        store->active_key = best_key;
        return OK;
    }

    return read_status;
}

/**
 * @brief 开始新记录。
 * @param[in,out] store 存储对象。
 * @param[in] kind 类型。
 * @param[in] key 业务键。
 * @param[in] length 正文长度。
 * @param[out] out_id 生成号。
 * @return OK、EINVAL、EBUSY 或 EIO。
 */
status_t store_begin(store_t *store, uint8_t kind, uint64_t key, uint32_t length,
                     uint32_t *out_id)
{
    if (store == NULL || store->map == NULL || out_id == NULL) {
        return EINVAL;
    }

    if (store->state == STORE_STATE_WRITING) {
        return EBUSY;
    }

    uint8_t target = store->active_valid ? (uint8_t)(store->active_bank ^ 1U) : 0U;
    flash_area_t area = { 0 };

    if (bank_area(store, target, &area) != OK ||
        length > area.length - STORE_HEADER_BYTES) {
        return EINVAL;
    }

    if (bank_erase(store, target) != OK) {
        store->state = STORE_STATE_IDLE;
        return EIO;
    }

    uint32_t generation = store->active_valid ? store->active_id + 1U : 1U;

    if (generation == 0U) {
        generation = 1U;
    }

    store->txn_bank = target;
    store->txn_kind = kind;
    store->txn_key = key;
    store->txn_length = length;
    store->txn_written = 0U;
    store->txn_id = generation;
    store->state = STORE_STATE_WRITING;
    *out_id = generation;
    return OK;
}

/**
 * @brief 顺序写入正文。
 * @param[in,out] store 存储对象。
 * @param[in] id 生成号。
 * @param[in] offset 偏移。
 * @param[in] data 输入。
 * @param[in] length 长度。
 * @return OK、EINVAL 或 EIO。
 */
status_t store_write(store_t *store, uint32_t id, uint32_t offset,
                     const void *data, size_t length)
{
    if (store == NULL || store->state != STORE_STATE_WRITING ||
        id != store->txn_id || offset != store->txn_written ||
        length > (size_t)(store->txn_length - store->txn_written) ||
        (length != 0U && data == NULL)) {
        return EINVAL;
    }

    if (length == 0U) {
        return OK;
    }

    if (bank_write(store, store->txn_bank, STORE_HEADER_BYTES + offset,
                   data, (uint32_t)length) != OK) {
        return EIO;
    }

    store->txn_written += (uint32_t)length;
    return OK;
}

/**
 * @brief 写记录头并提交事务。
 * @param[in,out] store 存储对象。
 * @param[in] id 生成号。
 * @return OK、EINVAL 或 EIO。
 */
status_t store_commit(store_t *store, uint32_t id)
{
    if (store == NULL || store->state != STORE_STATE_WRITING ||
        id != store->txn_id || store->txn_written != store->txn_length) {
        return EINVAL;
    }

    uint8_t header[STORE_HEADER_BYTES] = { 0 };

    write_le32(header, STORE_MAGIC);
    header[4] = store->txn_kind;
    header[5] = (uint8_t)STORE_VERSION;
    write_le16(header + 6U, STORE_HEADER_BYTES);
    write_le64(header + 8U, store->txn_key);
    write_le32(header + 16U, store->txn_length);
    write_le32(header + 20U, store->txn_id);

    uint32_t crc = 0U;

    if (!record_crc(store, store->txn_bank, header, store->txn_length, &crc)) {
        store->state = STORE_STATE_ABORTED;
        return EIO;
    }

    write_le32(header + STORE_CRC_OFFSET, crc);
    write_le32(header + STORE_MARKER_OFFSET, STORE_MARKER);

    if (bank_write(store, store->txn_bank, 0U, header, STORE_HEADER_BYTES) != OK) {
        store->state = STORE_STATE_ABORTED;
        return EIO;
    }

    store->active_bank = store->txn_bank;
    store->active_valid = true;
    store->active_id = store->txn_id;
    store->active_kind = store->txn_kind;
    store->active_key = store->txn_key;
    store->active_length = store->txn_length;
    store->state = STORE_STATE_COMMITTED;
    return OK;
}

/**
 * @brief 取消写入事务。
 * @param[in,out] store 存储对象。
 * @param[in] id 生成号。
 * @return OK 或 EINVAL。
 */
status_t store_abort(store_t *store, uint32_t id)
{
    if (store == NULL || store->state != STORE_STATE_WRITING ||
        id != store->txn_id) {
        return EINVAL;
    }

    store->state = STORE_STATE_ABORTED;
    return OK;
}

/**
 * @brief 读取当前有效记录正文。
 * @param[in,out] store 存储对象。
 * @param[in] id 有效记录生成号。
 * @param[in] offset 正文偏移。
 * @param[out] out 输出。
 * @param[in] length 长度。
 * @return OK、EINVAL 或 EIO。
 */
status_t store_read(store_t *store, uint32_t id, uint32_t offset, void *out,
                    size_t length)
{
    if (store == NULL || !store->active_valid || id != store->active_id ||
        (length != 0U && out == NULL) ||
        offset > store->active_length ||
        length > (size_t)(store->active_length - offset)) {
        return EINVAL;
    }

    if (length == 0U) {
        return OK;
    }

    return bank_read(store, store->active_bank, STORE_HEADER_BYTES + offset,
                     out, (uint32_t)length);
}

/**
 * @brief 查询记录状态。
 * @param[in] store 存储对象。
 * @param[in] id 生成号。
 * @param[out] out 状态。
 * @return OK、EINVAL 或 EAGAIN。
 */
status_t store_status(const store_t *store, uint32_t id, store_state_t *out)
{
    if (store == NULL || out == NULL) {
        return EINVAL;
    }

    if (store->active_valid && id == store->active_id) {
        *out = store->state == STORE_STATE_ARCHIVED ? STORE_STATE_ARCHIVED : STORE_STATE_COMMITTED;
        return OK;
    }

    if (store->state == STORE_STATE_WRITING && id == store->txn_id) {
        *out = STORE_STATE_WRITING;
        return OK;
    }

    if (store->state == STORE_STATE_ABORTED && id == store->txn_id) {
        *out = STORE_STATE_ABORTED;
        return OK;
    }

    return EAGAIN;
}

/**
 * @brief 在当前有效记录上设置内存归档标记。
 * @param[in,out] store 存储对象。
 * @param[in] id 有效记录生成号。
 * @return OK 或 EINVAL。
 */
status_t store_mark_archived(store_t *store, uint32_t id)
{
    if (store == NULL || !store->active_valid || id != store->active_id) {
        return EINVAL;
    }

    store->state = STORE_STATE_ARCHIVED;
    return OK;
}

/**
 * @brief 空步进实现。
 * @param[in,out] store 未使用。
 * @param[in] now_us 未使用。
 * @param[in] budget 未使用。
 * @return UINT64_MAX。
 */
uint64_t store_step(store_t *store, uint64_t now_us, unsigned budget)
{
    (void)store;
    (void)now_us;
    (void)budget;
    return UINT64_MAX;
}
