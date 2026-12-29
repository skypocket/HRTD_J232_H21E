/**
 * @file test_params.c
 * @brief 参数服务主机测试
 * @details 用 RAM Flash 介质验证默认值、批量提交、修订号、范围/只读/重复校验、
 *          持久记录重新加载和失败不影响活动快照。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "flash_map.h"
#include "params.h"

#include <assert.h>
#include <string.h>

static uint8_t s_media[FLASH_MAP_F407_CAPACITY]; /**< 模拟 Flash。 */

/** @brief 读取模拟介质。 @param[in] ctx 未使用。 @param[in] addr 地址。 @param[out] out 输出。 @param[in] len 长度。 @return 合法时为 true。 */
static bool media_read(void *ctx, uint32_t addr, void *out, size_t len)
{
    (void)ctx;
    if (addr < FLASH_MAP_F407_BASE ||
        len > FLASH_MAP_F407_CAPACITY - (addr - FLASH_MAP_F407_BASE)) {
        return false;
    }
    memcpy(out, s_media + (addr - FLASH_MAP_F407_BASE), len);
    return true;
}

/** @brief 写入模拟介质。 @param[in] ctx 未使用。 @param[in] addr 地址。 @param[in] data 输入。 @param[in] len 长度。 @return 合法时为 true。 */
static bool media_program(void *ctx, uint32_t addr, const void *data, size_t len)
{
    (void)ctx;
    if (addr < FLASH_MAP_F407_BASE ||
        len > FLASH_MAP_F407_CAPACITY - (addr - FLASH_MAP_F407_BASE)) {
        return false;
    }
    memcpy(s_media + (addr - FLASH_MAP_F407_BASE), data, len);
    return true;
}

/** @brief 擦除模拟介质。 @param[in] ctx 未使用。 @param[in] addr 地址。 @param[in] len 长度。 @return 合法时为 true。 */
static bool media_erase(void *ctx, uint32_t addr, uint32_t len)
{
    (void)ctx;
    if (addr < FLASH_MAP_F407_BASE ||
        len > FLASH_MAP_F407_CAPACITY - (addr - FLASH_MAP_F407_BASE)) {
        return false;
    }
    memset(s_media + (addr - FLASH_MAP_F407_BASE), 0xFF, len);
    return true;
}

/**
 * @brief 建立参数服务。
 * @param[out] map 模拟分区映射，须保持到存储测试结束。
 * @param[out] store 待初始化的存储实例。
 * @param[out] params 绑定存储实例的参数服务。
 * @param[in] areas 测试持有的两份分区描述。
 * @param[in] medium 模拟读写接口，在测试期间有效。
 * @param[in] schema 测试参数表，须在服务使用期间有效。
 */
static void setup(flash_map_t *map, store_t *store, params_t *params,
                  const flash_area_t *areas, const flash_medium_t *medium,
                  const param_schema_t *schema)
{
    memset(s_media, 0xFF, sizeof(s_media));
    assert(flash_map_init(map, areas, 2U) == OK);
    assert(flash_map_bind(map, medium) == OK);
    assert(store_init(store, map) == OK);
    assert(params_init(params, store, schema) == OK);
}

/**
 * @brief 读取 u16 参数。
 * @param[in] params 已初始化的参数服务，借用至返回。
 * @param[in] id 期望为双字节的参数编号。
 * @return 断言读取成功后还原的 16 位参数值。
 */
static uint16_t read_u16(const params_t *params, uint16_t id)
{
    uint8_t value[2];
    size_t length = 0U;
    uint32_t rev  = 0U;

    assert(params_read(params, id, value, sizeof(value), &length, &rev) == OK);
    assert(length == sizeof(value));
    return (uint16_t)((uint16_t)value[0] | ((uint16_t)value[1] << 8U));
}

/**
 * @brief 读取 u32 参数。
 * @param[in] params 已初始化的参数服务，借用至返回。
 * @param[in] id 期望为四字节的参数编号。
 * @return 断言读取成功后还原的 32 位参数值。
 */
static uint32_t read_u32(const params_t *params, uint16_t id)
{
    uint8_t value[4];
    size_t length = 0U;
    uint32_t rev  = 0U;

    assert(params_read(params, id, value, sizeof(value), &length, &rev) == OK);
    assert(length == sizeof(value));
    return (uint32_t)value[0] | ((uint32_t)value[1] << 8U) |
           ((uint32_t)value[2] << 16U) | ((uint32_t)value[3] << 24U);
}

/** @brief 执行参数服务测试。 @return 全部通过时为零。 */
int main(void)
{
    static const uint8_t default_a[2]   = {100U, 0U};
    static const uint8_t default_b[4]   = {0x78U, 0x56U, 0x34U, 0x12U};
    static const uint8_t default_ro[2]  = {5U, 0U};
    static const param_desc_t entries[] = {
        {.id = 0x0100U, .type = PARAM_TYPE_U16, .length = 2U, .writable = true, .default_value = default_a, .minimum = 0, .maximum = 1000},
        {.id = 0x0101U, .type = PARAM_TYPE_U32, .length = 4U, .writable = true, .default_value = default_b, .minimum = 0, .maximum = 0xFFFFFFFFLL},
        {.id = 0x0102U, .type = PARAM_TYPE_I16, .length = 2U, .writable = false, .default_value = default_ro, .minimum = -100, .maximum = 100}};
    static const param_schema_t schema = {
        .schema_version = 1U, .entries = entries, .count = 3U};
    static const flash_area_t areas[] = {
        {.part = FLASH_PART_META_A, .start = 0x08008000U, .length = 0x4000U, .erase_unit = 0x4000U, .writable = true},
        {.part = FLASH_PART_META_B, .start = 0x0800C000U, .length = 0x4000U, .erase_unit = 0x4000U, .writable = true}};
    const flash_medium_t medium = {
        .ctx = NULL, .read = media_read, .program = media_program, .erase = media_erase};
    flash_map_t map = {0};
    store_t store   = {0};
    params_t params = {0};

    setup(&map, &store, &params, areas, &medium, &schema);
    assert(read_u16(&params, 0x0100U) == 100U);
    assert(read_u32(&params, 0x0101U) == 0x12345678U);

    uint16_t schema_version = 0U;
    uint32_t cfg_rev        = 99U;
    assert(params_get_revision(&params, &schema_version, &cfg_rev) == OK);
    assert(schema_version == 1U && cfg_rev == 0U);

    const uint8_t new_a[2]         = {0x0EU, 0x01U};
    const uint8_t new_b[4]         = {0x7BU, 0U, 0U, 0U};
    const param_change_t changes[] = {
        {.id = 0x0100U, .length = 2U, .value = new_a},
        {.id = 0x0101U, .length = 4U, .value = new_b}};
    uint32_t op           = 0U;
    param_result_t result = {0};

    assert(params_submit(&params, changes, 2U, 0U, &op) == OK);
    assert(params_result(&params, op, &result) == OK);
    assert(result.status == OK && result.cfg_rev == 1U);
    assert(read_u16(&params, 0x0100U) == 270U);
    assert(read_u32(&params, 0x0101U) == 123U);

    assert(params_submit(&params, changes, 2U, 0U, &op) == EAGAIN);
    assert(params_result(&params, op, &result) == OK);
    assert(result.status == EAGAIN && result.cfg_rev == 1U);

    const uint8_t too_large[2]     = {0xE9U, 0x03U};
    const param_change_t bad_range = {.id = 0x0100U, .length = 2U, .value = too_large};

    assert(params_submit(&params, &bad_range, 1U, 1U, &op) == EINVAL);
    assert(params_result(&params, op, &result) == OK);
    assert(result.failed_id == 0x0100U && result.cfg_rev == 1U);
    assert(read_u16(&params, 0x0100U) == 270U);

    const uint8_t ro[2]               = {6U, 0U};
    const param_change_t bad_readonly = {.id = 0x0102U, .length = 2U, .value = ro};

    assert(params_submit(&params, &bad_readonly, 1U, 1U, &op) == EINVAL);
    assert(params_result(&params, op, &result) == OK && result.failed_id == 0x0102U);

    const uint8_t unknown[2]         = {0U, 0U};
    const param_change_t bad_unknown = {.id = 0x9999U, .length = 2U, .value = unknown};

    assert(params_submit(&params, &bad_unknown, 1U, 1U, &op) == EINVAL);
    assert(params_result(&params, op, &result) == OK && result.failed_id == 0x9999U);

    const param_change_t duplicate[] = {changes[0], changes[0]};

    assert(params_submit(&params, duplicate, 2U, 1U, &op) == EINVAL);

    params_t reloaded = {0};
    assert(params_init(&reloaded, &store, &schema) == OK);
    assert(read_u16(&reloaded, 0x0100U) == 270U);
    assert(read_u32(&reloaded, 0x0101U) == 123U);
    assert(params_get_revision(&reloaded, &schema_version, &cfg_rev) == OK);
    assert(schema_version == 1U && cfg_rev == 1U);
    assert(params_result(&reloaded, op, &result) == EAGAIN);
    assert(params_step(&reloaded, 1000U, 4U) == UINT64_MAX);
    return 0;
}
