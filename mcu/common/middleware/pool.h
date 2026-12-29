/**
 * @file pool.h
 * @brief 固定块长静态内存池
 * @details 每个块有唯一编号，编号仅在借用期有效。池用 32 位空闲位图记录块归属，
 *          越界和重复归还会被拒绝并计数，便于发现描述符转交错误。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版，按软件设计方案 4.3 节和附录 A.2 改为 status_t 接口并增加统计。
 */
#ifndef POOL_H
#define POOL_H

#include "device/status.h"

#include <stddef.h>
#include <stdint.h>

/** @brief 位图最多管理 32 个块。 */
enum {
    POOL_BLOCKS_MAX = 32U
};

/** @brief 内存池运行统计。 */
typedef struct {
    uint16_t capacity;         /**< 总块数。 */
    uint16_t in_use;           /**< 当前借用块数。 */
    uint16_t high_water;       /**< 历史最大借用数。 */
    uint32_t exhausted_count;  /**< 取块失败的累计次数。 */
    uint32_t bad_return_count; /**< 非法或重复归还的累计次数。 */
} pool_stats_t;

/** @brief 静态块池控制块，实例生命周期内 memory 指针保持不变。 */
typedef struct {
    uint8_t *memory;           /**< 连续块存储首地址。 */
    size_t block_size;         /**< 单块字节数。 */
    uint32_t available;        /**< 空闲位图，1 表示空闲。 */
    uint16_t capacity;         /**< 总块数。 */
    uint16_t in_use;           /**< 当前借用块数。 */
    uint16_t high_water;       /**< 历史最大借用数。 */
    uint32_t exhausted_count;  /**< 取块失败次数。 */
    uint32_t bad_return_count; /**< 非法归还次数。 */
} pool_t;

/**
 * @brief 用调用方静态存储初始化块池。
 * @param[out] pool 未发布的池对象。
 * @param[in] memory 至少 size × count 字节，放结构体时由调用方保证对齐。
 * @param[in] size 每块字节数，必须大于零。
 * @param[in] count 块数，范围 1 至 POOL_BLOCKS_MAX。
 * @retval OK 全部块空闲。
 * @retval EINVAL 参数为空、容量越界或乘积溢出。
 * @note 初始化不可与其它上下文并发；本函数不修改 memory 内容。
 */
status_t pool_init(pool_t *pool, void *memory, size_t size, uint16_t count);

/**
 * @brief 取得一个空闲块并获得写所有权。
 * @param[in,out] pool 已初始化池。
 * @param[out] out_id 成功时写入块编号。
 * @param[out] out_ptr 成功时写入块首地址，允许为空以只取编号。
 * @retval OK 已取得一个块。
 * @retval EBUSY 没有空闲块。
 * @retval EINVAL 池为空。
 * @note 失败时输出保持原值；分配ID在释放前不得再次用于取块。
 */
status_t pool_take(pool_t *pool, uint16_t *out_id, void **out_ptr);

/**
 * @brief 根据当前借用编号取得块地址。
 * @param[in] pool 已初始化池。
 * @param[in] id 持有中的块编号。
 * @return 块首地址；越界或未占用时返回 NULL。
 * @note 返回地址只在借用期内有效，归还后不得继续读写。
 */
void *pool_ptr(const pool_t *pool, uint16_t id);

/**
 * @brief 归还一个块；越界或重复归还不会破坏位图。
 * @param[in,out] pool 已初始化池。
 * @param[in] id 调用方当前持有的编号。
 * @retval OK 已释放。
 * @retval EINVAL 池为空或编号越界。
 * @retval EBUSY 块原本空闲，说明调用方重复释放；位图保持不变。
 * @note 归还后该块可被立即重新分配，调用方须确保没有其它指针仍在引用。
 */
status_t pool_put(pool_t *pool, uint16_t id);

/**
 * @brief 读取当前借用块数和高水位。
 * @param[in] pool 已初始化池。
 * @param[out] out 统计快照。
 * @note 读取不加锁；用于诊断和容量复核，不作为分配依据。
 */
void pool_stats(const pool_t *pool, pool_stats_t *out);

#endif
