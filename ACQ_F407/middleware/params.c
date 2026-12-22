/**
 * @file params.c
 * @brief 参数快照、批量提交和持久记录实现
 * @details 参数记录带 schema 版本、配置修订号、正文长度和 CRC，存入双 Meta 区
 *          事务存储。提交前完成全部校验，成功持久化后才替换 RAM 快照。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "params.h"

#include "flash_map.h"

#include <string.h>

/** @brief 参数持久记录格式和存储键。 */
enum {
    PARAM_RECORD_HEADER = 20U,      /**< 记录头：魔数、版本、头长、版本号、长度、CRC。 */
    PARAM_RECORD_MAX = 256U,        /**< 最大内存记录。 */
    PARAM_STORE_KIND = 1U,          /**< 参数记录类型。 */
    PARAM_HEADER_BYTES_OFFSET = 6U, /**< header_bytes 偏移。 */
    PARAM_SCHEMA_OFFSET = 4U,       /**< schema_version 偏移。 */
    PARAM_REV_OFFSET = 8U,          /**< cfg_rev 偏移。 */
    PARAM_PAYLOAD_LENGTH_OFFSET = 12U, /**< payload_len 偏移。 */
    PARAM_CRC_OFFSET = 16U          /**< CRC 偏移。 */
};

static const uint32_t PARAM_MAGIC = 0x5041524DU;          /**< "PARM"。 */
static const uint64_t PARAM_STORE_KEY = 0x504152414D535631ULL; /**< "PARAMSV1"。 */

/** @brief 读取小端 16 位。 @param[in] bytes 两字节。 @return 字段值。 */
static uint16_t read_le16(const uint8_t *bytes)
{
    return (uint16_t)((uint16_t)bytes[0] | ((uint16_t)bytes[1] << 8U));
}

/** @brief 读取小端 32 位。 @param[in] bytes 四字节。 @return 字段值。 */
static uint32_t read_le32(const uint8_t *bytes)
{
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8U) |
           ((uint32_t)bytes[2] << 16U) | ((uint32_t)bytes[3] << 24U);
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

/**
 * @brief 更新 IEEE CRC-32 状态。
 * @param[in] crc 未取反状态，初值 0xFFFFFFFF。
 * @param[in] data 输入。
 * @param[in] length 输入长度。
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
 * @brief 计算记录头前缀加正文的 CRC。
 * @param[in] header 20 字节记录头，覆盖前 16 字节。
 * @param[in] payload 正文。
 * @param[in] payload_length 正文长度。
 * @return CRC-32 结果。
 */
static uint32_t record_crc(const uint8_t *header, const uint8_t *payload,
                           uint32_t payload_length)
{
    uint32_t crc = crc32_update(UINT32_C(0xFFFFFFFF), header, 16U);

    crc = crc32_update(crc, payload, payload_length);
    return crc ^ UINT32_C(0xFFFFFFFF);
}

/**
 * @brief 按类型判断长度是否合法。
 * @param[in] type 参数类型。
 * @return 期望字节数；非法类型返回 0。
 */
static uint8_t type_length(uint8_t type)
{
    switch (type) {
    case PARAM_TYPE_U16:
    case PARAM_TYPE_I16:
        return 2U;
    case PARAM_TYPE_U32:
    case PARAM_TYPE_I32:
        return 4U;
    default:
        return 0U;
    }
}

/**
 * @brief 将参数原始值转换为有符号 64 位用于范围比较。
 * @param[in] type 参数类型。
 * @param[in] bytes 原始字节。
 * @param[in] length 字节数。
 * @return 数值。
 */
static int64_t value_to_i64(uint8_t type, const uint8_t *bytes, uint8_t length)
{
    if (type == PARAM_TYPE_U16 && length == 2U) {
        return (int64_t)read_le16(bytes);
    }
    if (type == PARAM_TYPE_I16 && length == 2U) {
        return (int64_t)(int16_t)read_le16(bytes);
    }
    if (type == PARAM_TYPE_U32 && length == 4U) {
        return (int64_t)read_le32(bytes);
    }
    if (type == PARAM_TYPE_I32 && length == 4U) {
        return (int64_t)(int32_t)read_le32(bytes);
    }
    return 0;
}

/**
 * @brief 校验 schema 和默认值。
 * @param[in] schema 参数字典。
 * @return 合法时为 true。
 */
static bool validate_schema(const param_schema_t *schema)
{
    if (schema == NULL || schema->entries == NULL ||
        schema->count == 0U || schema->count > PARAMS_MAX_COUNT) {
        return false;
    }

    for (size_t i = 0U; i < schema->count; ++i) {
        const param_desc_t *desc = &schema->entries[i];
        uint8_t expected = type_length(desc->type);

        if (desc->id == 0U || expected == 0U || desc->length != expected ||
            desc->default_value == NULL || desc->minimum > desc->maximum) {
            return false;
        }

        int64_t value = value_to_i64(desc->type, desc->default_value, desc->length);

        if (value < desc->minimum || value > desc->maximum) {
            return false;
        }

        for (size_t j = 0U; j < i; ++j) {
            if (schema->entries[j].id == desc->id) {
                return false;
            }
        }
    }

    return true;
}

/**
 * @brief 在 schema 中查找参数下标。
 * @param[in] schema 参数字典。
 * @param[in] id 参数 ID。
 * @return 下标；未找到返回 PARAMS_MAX_COUNT。
 */
static size_t find_index(const param_schema_t *schema, uint16_t id)
{
    for (size_t i = 0U; i < schema->count; ++i) {
        if (schema->entries[i].id == id) {
            return i;
        }
    }

    return PARAMS_MAX_COUNT;
}

/**
 * @brief 把 schema 默认值复制到快照。
 * @param[in] schema 参数字典。
 * @param[out] values 值数组。
 */
static void load_defaults(const param_schema_t *schema,
                          uint8_t values[PARAMS_MAX_COUNT][PARAMS_MAX_VALUE])
{
    memset(values, 0, PARAMS_MAX_COUNT * PARAMS_MAX_VALUE);
    for (size_t i = 0U; i < schema->count; ++i) {
        memcpy(values[i], schema->entries[i].default_value, schema->entries[i].length);
    }
}

/**
 * @brief 编码当前快照为参数持久记录。
 * @param[in] params 参数服务实例。
 * @param[in] values 待编码的参数值快照。
 * @param[in] cfg_rev 记录中的配置修订号。
 * @param[out] record 输出记录。
 * @param[in] capacity 输出容量。
 * @param[out] out_length 记录长度。
 * @return 编码成功时为 true。
 */
static bool encode_record(const params_t *params,
                          uint8_t values[PARAMS_MAX_COUNT][PARAMS_MAX_VALUE],
                          uint32_t cfg_rev, uint8_t *record, size_t capacity,
                          size_t *out_length)
{
    const param_schema_t *schema = params->schema;
    size_t payload_length = 0U;

    for (size_t i = 0U; i < schema->count; ++i) {
        payload_length += 4U + schema->entries[i].length;
    }

    size_t total = PARAM_RECORD_HEADER + payload_length;

    if (total > capacity || total > PARAM_RECORD_MAX) {
        return false;
    }

    memset(record, 0, total);
    write_le32(record, PARAM_MAGIC);
    write_le16(record + PARAM_SCHEMA_OFFSET, schema->schema_version);
    write_le16(record + PARAM_HEADER_BYTES_OFFSET, PARAM_RECORD_HEADER);
    write_le32(record + PARAM_REV_OFFSET, cfg_rev);
    write_le32(record + PARAM_PAYLOAD_LENGTH_OFFSET, (uint32_t)payload_length);

    size_t offset = PARAM_RECORD_HEADER;

    for (size_t i = 0U; i < schema->count; ++i) {
        const param_desc_t *desc = &schema->entries[i];

        write_le16(record + offset, desc->id);
        write_le16(record + offset + 2U, desc->length);
        memcpy(record + offset + 4U, values[i], desc->length);
        offset += 4U + desc->length;
    }

    write_le32(record + PARAM_CRC_OFFSET,
               record_crc(record, record + PARAM_RECORD_HEADER, (uint32_t)payload_length));
    *out_length = total;
    return true;
}

/**
 * @brief 解析参数持久记录。
 * @param[in] schema 参数字典。
 * @param[in] record 输入记录。
 * @param[in] length 记录长度。
 * @param[in] values 解析输出。
 * @param[out] out_rev 配置修订号。
 * @return 魔数、版本、长度和 CRC 全部合法时为 true。
 */
static bool decode_record(const param_schema_t *schema, const uint8_t *record,
                          size_t length, uint8_t values[PARAMS_MAX_COUNT][PARAMS_MAX_VALUE],
                          uint32_t *out_rev)
{
    if (record == NULL || length < PARAM_RECORD_HEADER ||
        read_le32(record) != PARAM_MAGIC ||
        read_le16(record + PARAM_SCHEMA_OFFSET) != schema->schema_version ||
        read_le16(record + PARAM_HEADER_BYTES_OFFSET) != PARAM_RECORD_HEADER) {
        return false;
    }

    uint32_t payload_length = read_le32(record + PARAM_PAYLOAD_LENGTH_OFFSET);

    if (payload_length > length - PARAM_RECORD_HEADER ||
        record_crc(record, record + PARAM_RECORD_HEADER, payload_length) !=
            read_le32(record + PARAM_CRC_OFFSET)) {
        return false;
    }

    uint8_t temporary[PARAMS_MAX_COUNT][PARAMS_MAX_VALUE];
    uint32_t seen = 0U;

    load_defaults(schema, temporary);

    size_t offset = 0U;
    while (offset < payload_length) {
        if (payload_length - offset < 4U) {
            return false;
        }

        uint16_t id = read_le16(record + PARAM_RECORD_HEADER + offset);
        uint16_t item_length = read_le16(record + PARAM_RECORD_HEADER + offset + 2U);
        offset += 4U;

        if (item_length > payload_length - offset) {
            return false;
        }

        size_t index = find_index(schema, id);

        if (index != PARAMS_MAX_COUNT) {
            if (schema->entries[index].length != item_length ||
                (seen & (UINT32_C(1) << index)) != 0U) {
                return false;
            }
            memcpy(temporary[index], record + PARAM_RECORD_HEADER + offset, item_length);
            seen |= UINT32_C(1) << index;
        }

        offset += item_length;
    }

    memcpy(values, temporary, sizeof(temporary));
    *out_rev = read_le32(record + PARAM_REV_OFFSET);
    return true;
}

/**
 * @brief 初始化参数服务并加载持久快照。
 * @param[out] params 实例。
 * @param[in] store 存储。
 * @param[in] schema 字典。
 * @return OK、EINVAL 或 EIO。
 */
status_t params_init(params_t *params, store_t *store, const param_schema_t *schema)
{
    if (params == NULL || store == NULL || !validate_schema(schema)) {
        return EINVAL;
    }

    memset(params, 0, sizeof(*params));
    params->store = store;
    params->schema = schema;
    load_defaults(schema, params->values);
    params->cfg_rev = 0U;

    status_t status = store_recover(store);

    if (status == EIO || status == EINVAL) {
        return EIO;
    }

    if (status == OK && store->active_valid &&
        store->active_kind == PARAM_STORE_KIND && store->active_key == PARAM_STORE_KEY) {
        uint8_t record[PARAM_RECORD_MAX];

        if (store->active_length > sizeof(record)) {
            return OK;
        }

        if (store_read(store, store->active_id, 0U, record, store->active_length) != OK) {
            return EIO;
        }

        uint32_t rev = 0U;

        if (decode_record(schema, record, store->active_length, params->values, &rev)) {
            params->cfg_rev = rev;
        }
    }

    return OK;
}

/**
 * @brief 读取一个参数。
 * @param[in] params 实例。
 * @param[in] id 参数 ID。
 * @param[out] out 输出。
 * @param[in] capacity 容量。
 * @param[out] out_len 长度。
 * @param[out] out_rev 修订号。
 * @return OK、EINVAL 或 EAGAIN。
 */
status_t params_read(const params_t *params, uint16_t id, void *out, size_t capacity,
                     size_t *out_len, uint32_t *out_rev)
{
    if (params == NULL || params->schema == NULL || out == NULL ||
        out_len == NULL || out_rev == NULL) {
        return EINVAL;
    }

    size_t index = find_index(params->schema, id);

    if (index == PARAMS_MAX_COUNT) {
        return EAGAIN;
    }

    const param_desc_t *desc = &params->schema->entries[index];

    if (capacity < desc->length) {
        return EINVAL;
    }

    memcpy(out, params->values[index], desc->length);
    *out_len = desc->length;
    *out_rev = params->cfg_rev;
    return OK;
}

/**
 * @brief 记录一次提交结果。
 * @param[in,out] params 实例。
 * @param[in] op 操作号。
 * @param[in] status 结果。
 * @param[in] failed_id 失败参数。
 * @param[in] cfg_rev 修订号。
 * @return 传入的结果。
 */
static status_t set_result(params_t *params, uint32_t op, status_t status,
                           uint16_t failed_id, uint32_t cfg_rev)
{
    params->last_op = op;
    params->last_result.status = status;
    params->last_result.failed_id = failed_id;
    params->last_result.cfg_rev = cfg_rev;
    params->result_valid = true;
    return status;
}

/**
 * @brief 原子提交一批参数修改。
 * @param[in,out] params 实例。
 * @param[in] changes 修改项。
 * @param[in] count 数量。
 * @param[in] expected_rev 期望修订号。
 * @param[out] out_op 操作号。
 * @return status_t。
 */
status_t params_submit(params_t *params, const param_change_t *changes, size_t count,
                       uint32_t expected_rev, uint32_t *out_op)
{
    if (params == NULL || params->schema == NULL || out_op == NULL ||
        changes == NULL || count == 0U || count > PARAMS_MAX_COUNT) {
        return EINVAL;
    }

    uint32_t op = ++params->next_op;

    if (op == 0U) {
        op = ++params->next_op;
    }
    *out_op = op;

    if (expected_rev != params->cfg_rev) {
        return set_result(params, op, EAGAIN, 0U, params->cfg_rev);
    }

    uint8_t temporary[PARAMS_MAX_COUNT][PARAMS_MAX_VALUE];
    uint32_t seen = 0U;

    memcpy(temporary, params->values, sizeof(temporary));

    for (size_t i = 0U; i < count; ++i) {
        const param_change_t *change = &changes[i];

        if (change->value == NULL) {
            return set_result(params, op, EINVAL, change->id, params->cfg_rev);
        }

        size_t index = find_index(params->schema, change->id);

        if (index == PARAMS_MAX_COUNT) {
            return set_result(params, op, EINVAL, change->id, params->cfg_rev);
        }

        const param_desc_t *desc = &params->schema->entries[index];

        if (!desc->writable || change->length != desc->length ||
            (seen & (UINT32_C(1) << index)) != 0U) {
            return set_result(params, op, EINVAL, change->id, params->cfg_rev);
        }

        int64_t value = value_to_i64(desc->type, change->value, desc->length);

        if (value < desc->minimum || value > desc->maximum) {
            return set_result(params, op, EINVAL, change->id, params->cfg_rev);
        }

        memcpy(temporary[index], change->value, desc->length);
        seen |= UINT32_C(1) << index;
    }

    uint32_t new_rev = params->cfg_rev + 1U;
    uint8_t record[PARAM_RECORD_MAX];
    size_t record_length = 0U;

    if (!encode_record(params, temporary, new_rev, record, sizeof(record), &record_length)) {
        return set_result(params, op, EINVAL, 0U, params->cfg_rev);
    }

    uint32_t id = 0U;
    status_t status = store_begin(params->store, PARAM_STORE_KIND, PARAM_STORE_KEY,
                                  (uint32_t)record_length, &id);

    if (status == OK) {
        status = store_write(params->store, id, 0U, record, record_length);
    }

    if (status == OK) {
        status = store_commit(params->store, id);
    }

    if (status != OK) {
        (void)store_abort(params->store, id);
        return set_result(params, op, status, 0U, params->cfg_rev);
    }

    for (size_t i = 0U; i < params->schema->count; ++i) {
        memcpy(params->values[i], temporary[i], params->schema->entries[i].length);
    }

    params->cfg_rev = new_rev;
    return set_result(params, op, OK, 0U, new_rev);
}

/**
 * @brief 查询最近一次提交结果。
 * @param[in] params 实例。
 * @param[in] op 操作号。
 * @param[out] out 结果。
 * @return OK、EINVAL 或 EAGAIN。
 */
status_t params_result(params_t *params, uint32_t op, param_result_t *out)
{
    if (params == NULL || out == NULL) {
        return EINVAL;
    }

    if (!params->result_valid || op != params->last_op) {
        return EAGAIN;
    }

    *out = params->last_result;
    return OK;
}

/**
 * @brief 同步参数服务的空步进。
 * @param[in,out] params 未使用。
 * @param[in] now_us 未使用。
 * @param[in] budget 未使用。
 * @return UINT64_MAX。
 */
uint64_t params_step(params_t *params, uint64_t now_us, unsigned budget)
{
    (void)params;
    (void)now_us;
    (void)budget;
    return UINT64_MAX;
}

/**
 * @brief 查询 schema 版本和配置修订号。
 * @param[in] params 实例。
 * @param[out] out_schema_version schema 版本。
 * @param[out] out_cfg_rev 配置修订号。
 * @return OK 或 EINVAL。
 */
status_t params_get_revision(const params_t *params, uint16_t *out_schema_version,
                             uint32_t *out_cfg_rev)
{
    if (params == NULL || params->schema == NULL ||
        out_schema_version == NULL || out_cfg_rev == NULL) {
        return EINVAL;
    }

    *out_schema_version = params->schema->schema_version;
    *out_cfg_rev = params->cfg_rev;
    return OK;
}
