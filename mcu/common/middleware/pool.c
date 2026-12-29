/**
 * @file pool.c
 * @brief 静态块内存池实现
 * @details 位图置位表示空闲，取块使用最低空闲位，归还只清除当前占用位。
 *          所有状态更新在 os_lock()/os_unlock() 保护的临界区内完成。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "pool.h"

#include "device/os.h"

#include <stdbool.h>

/**
 * @brief 校验块数并在池对象中建立全空闲位图。
 * @param[in,out] pool 目标对象。
 * @param[in] memory 块存储。
 * @param[in] size 块长。
 * @param[in] count 块数。
 * @return 参数有效时为 OK；否则不存在可发布状态。
 * @note 位图右移 POOL_BLOCKS_MAX - count 后低 count 位全为 1，不需要逐块初始化。
 */
status_t pool_init(pool_t *pool, void *memory, size_t size, uint16_t count)
{
    if (pool == NULL || memory == NULL || size == 0U || count == 0U ||
        count > POOL_BLOCKS_MAX || size > SIZE_MAX / count) {
        return EINVAL;
    }

    *pool = (pool_t){
        .memory     = (uint8_t *)memory,
        .block_size = size,
        .available  = UINT32_MAX >> (POOL_BLOCKS_MAX - count),
        .capacity   = count};
    return OK;
}

/**
 * @brief 从位图中选择最低空闲块。
 * @param[in,out] pool 池。
 * @param[out] out_id 取得编号。
 * @param[out] out_ptr 取得数据地址。
 * @return OK 或 EBUSY；池为空时返回 EBUSY 且不修改输出。
 * @note 若位图与 in_use 不一致，本函数信任位图；维护两者一致由所有入口保证。
 */
status_t pool_take(pool_t *pool, uint16_t *out_id, void **out_ptr)
{
    if (pool == NULL || out_id == NULL) {
        return EINVAL;
    }

    uint32_t key = os_lock();

    if (pool->available == 0U) {
        ++pool->exhausted_count;
        os_unlock(key);
        return EBUSY;
    }

    uint32_t bit   = pool->available & (0U - pool->available);
    uint16_t index = 0U;
    uint32_t scan  = bit;

    while ((scan & 1U) == 0U) {
        scan >>= 1U;
        ++index;
    }

    pool->available &= ~bit;
    ++pool->in_use;
    if (pool->in_use > pool->high_water) {
        pool->high_water = pool->in_use;
    }
    os_unlock(key);

    *out_id = index;
    if (out_ptr != NULL) {
        *out_ptr = pool->memory + (size_t)index * pool->block_size;
    }
    return OK;
}

/**
 * @brief 返回当前占用块的地址。
 * @param[in] pool 池。
 * @param[in] id 块编号。
 * @return 借用中的块地址；越界或空闲时返回 NULL。
 * @note 读取位图快照后立即返回地址；并发释放可能使该地址随后失效，调用者必须持有所有权。
 */
void *pool_ptr(const pool_t *pool, uint16_t id)
{
    if (pool == NULL || id >= pool->capacity) {
        return NULL;
    }

    uint32_t key = os_lock();
    bool held    = (pool->available & (UINT32_C(1) << id)) == 0U;

    os_unlock(key);
    return held ? pool->memory + (size_t)id * pool->block_size : NULL;
}

/**
 * @brief 归还当前借用的块，并拒绝重复释放。
 * @param[in,out] pool 池。
 * @param[in] id 块编号。
 * @return OK 成功；EINVAL 越界；EBUSY 重复归还。
 * @note 重复归还不会改变位图，避免把正在使用的块误标为空闲。
 */
status_t pool_put(pool_t *pool, uint16_t id)
{
    if (pool == NULL || id >= pool->capacity) {
        return EINVAL;
    }

    uint32_t key = os_lock();
    uint32_t bit = UINT32_C(1) << id;
    bool held    = (pool->available & bit) == 0U;

    if (!held) {
        ++pool->bad_return_count;
        os_unlock(key);
        return EBUSY;
    }

    pool->available |= bit;
    --pool->in_use;
    os_unlock(key);
    return OK;
}

/**
 * @brief 输出池容量、当前占用与错误计数。
 * @param[in] pool 池。
 * @param[out] out 统计快照。
 * @note 允许 pool 为空，此时输出保持原值。
 */
void pool_stats(const pool_t *pool, pool_stats_t *out)
{
    if (pool == NULL || out == NULL) {
        return;
    }

    out->capacity         = pool->capacity;
    out->in_use           = pool->in_use;
    out->high_water       = pool->high_water;
    out->exhausted_count  = pool->exhausted_count;
    out->bad_return_count = pool->bad_return_count;
}
