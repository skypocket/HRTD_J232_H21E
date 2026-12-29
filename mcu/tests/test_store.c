/**
 * @file test_store.c
 * @brief 双元数据区事务存储主机测试
 * @details 用 1 MiB RAM 介质模拟 Flash，覆盖空恢复、双区提交、掉电残留、旧记录回退、
 *          顺序写入限制、取消和状态查询。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "flash_map.h"
#include "store.h"

#include <assert.h>
#include <string.h>

static uint8_t s_media[FLASH_MAP_F407_CAPACITY]; /**< 模拟 Flash。 */

/**
 * @brief 读取模拟介质。
 * @param[in] ctx 未使用。
 * @param[in] address 绝对地址。
 * @param[out] out 输出。
 * @param[in] length 长度。
 * @return 地址范围合法时为 true。
 */
static bool media_read(void *ctx, uint32_t address, void *out, size_t length)
{
    (void)ctx;
    if (address < FLASH_MAP_F407_BASE ||
        length > FLASH_MAP_F407_CAPACITY - (address - FLASH_MAP_F407_BASE)) {
        return false;
    }
    memcpy(out, s_media + (address - FLASH_MAP_F407_BASE), length);
    return true;
}

/**
 * @brief 写入模拟介质。
 * @param[in] ctx 未使用。
 * @param[in] address 绝对地址。
 * @param[in] data 输入。
 * @param[in] length 长度。
 * @return 地址范围合法时为 true。
 */
static bool media_program(void *ctx, uint32_t address, const void *data, size_t length)
{
    (void)ctx;
    if (address < FLASH_MAP_F407_BASE ||
        length > FLASH_MAP_F407_CAPACITY - (address - FLASH_MAP_F407_BASE)) {
        return false;
    }
    memcpy(s_media + (address - FLASH_MAP_F407_BASE), data, length);
    return true;
}

/**
 * @brief 擦除模拟介质，填充 0xFF。
 * @param[in] ctx 未使用。
 * @param[in] address 绝对地址。
 * @param[in] length 长度。
 * @return 地址范围合法时为 true。
 */
static bool media_erase(void *ctx, uint32_t address, uint32_t length)
{
    (void)ctx;
    if (address < FLASH_MAP_F407_BASE ||
        length > FLASH_MAP_F407_CAPACITY - (address - FLASH_MAP_F407_BASE)) {
        return false;
    }
    memset(s_media + (address - FLASH_MAP_F407_BASE), 0xFF, length);
    return true;
}

/**
 * @brief 建立 Meta A/B 分区和存储实例。
 * @param[out] map 模拟分区映射，须保持到存储测试结束。
 * @param[in] areas 测试持有的两份分区描述。
 * @param[in] medium 模拟读写接口，在测试期间有效。
 * @param[out] store 待初始化的存储实例。
 */
static void setup(flash_map_t *map, const flash_area_t *areas, const flash_medium_t *medium,
                  store_t *store)
{
    memset(s_media, 0xFF, sizeof(s_media));
    assert(flash_map_init(map, areas, 2U) == OK);
    assert(flash_map_bind(map, medium) == OK);
    assert(store_init(store, map) == OK);
}

/**
 * @brief 提交一条指定长度的测试记录。
 * @param[in,out] store 已初始化的测试存储，本次提交切换活动区。
 * @param[in] kind 记录类型。
 * @param[in] key 测试记录的查询键。
 * @param[in] length 记录字节数，须能放入测试缓冲。
 * @param[in] seed 用于生成可核对正文的初值。
 * @param[out] id 事务编号，返回后可用于查询结果。
 */
static void commit_record(store_t *store, uint8_t kind, uint64_t key, uint32_t length,
                          uint8_t seed, uint32_t *id)
{
    uint8_t data[64];

    assert(length <= sizeof(data));
    for (uint32_t i = 0U; i < length; ++i) {
        data[i] = (uint8_t)(seed + i);
    }

    assert(store_begin(store, kind, key, length, id) == OK);
    assert(store_write(store, *id, 0U, data, length) == OK);
    assert(store_commit(store, *id) == OK);
}

/** @brief 执行存储测试。 @return 全部通过时为零。 */
int main(void)
{
    static const flash_area_t areas[] = {
        {.part = FLASH_PART_META_A, .start = 0x08008000U, .length = 0x4000U, .erase_unit = 0x4000U, .writable = true},
        {.part = FLASH_PART_META_B, .start = 0x0800C000U, .length = 0x4000U, .erase_unit = 0x4000U, .writable = true}};
    const flash_medium_t medium = {
        .ctx = NULL, .read = media_read, .program = media_program, .erase = media_erase};
    flash_map_t map = {0};
    store_t store   = {0};
    uint32_t id     = 0U;

    setup(&map, areas, &medium, &store);
    assert(store_recover(&store) == EAGAIN);

    commit_record(&store, 0x22U, 0x1122334455667788ULL, 64U, 1U, &id);
    assert(id == 1U);
    assert(store_recover(&store) == OK && store.active_id == 1U && store.active_length == 64U);
    assert(store.active_bank == 0U && store.active_kind == 0x22U);

    uint8_t data[64];

    assert(store_read(&store, 1U, 0U, data, sizeof(data)) == OK);
    for (size_t i = 0U; i < sizeof(data); ++i) {
        assert(data[i] == (uint8_t)(1U + i));
    }

    assert(store_status(&store, 1U, &(store_state_t){0}) == OK);
    assert(store_status(&store, 7U, &(store_state_t){0}) == EAGAIN);

    commit_record(&store, 0x23U, 0x0102030405060708ULL, 32U, 2U, &id);
    assert(id == 2U);
    assert(store_recover(&store) == OK);
    assert(store.active_id == 2U && store.active_bank == 1U);

    s_media[0x0C000U + 32U + 5U] ^= 0x5AU;
    assert(store_recover(&store) == OK && store.active_id == 1U && store.active_bank == 0U);

    assert(store_begin(&store, 0x24U, 9U, 16U, &id) == OK);
    uint8_t partial[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    assert(store_write(&store, id, 0U, partial, sizeof(partial)) == OK);
    assert(store_write(&store, id, 4U, partial, sizeof(partial)) == EINVAL);
    assert(store_commit(&store, id) == EINVAL);
    assert(store_recover(&store) == OK && store.active_id == 1U);

    assert(store_begin(&store, 0x25U, 10U, 16U, &id) == OK);
    assert(store_abort(&store, id) == OK);
    assert(store_recover(&store) == OK && store.active_id == 1U);

    commit_record(&store, 0x26U, 11U, 8U, 9U, &id);
    assert(store.active_id == 2U);
    assert(store_mark_archived(&store, id) == OK);
    store_state_t state = STORE_STATE_IDLE;
    assert(store_status(&store, id, &state) == OK && state == STORE_STATE_ARCHIVED);
    assert(store_step(&store, 1000U, 4U) == UINT64_MAX);
    return 0;
}
