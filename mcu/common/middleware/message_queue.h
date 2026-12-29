/**
 * @file message_queue.h
 * @brief 固定项长、固定容量的消息队列
 * @details 队列按值复制描述符，报文本体由内存池持有。读写位置和占用数在同一临界区
 *          更新，允许任务与中断并发生产、单一消费者在任务上下文取出。所有操作非阻塞。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版，按软件设计方案 4.2 节改为 status_t 接口并增加排空、ISR 和统计。
 */
#ifndef MESSAGE_QUEUE_H
#define MESSAGE_QUEUE_H

#include "device/status.h"

#include <stddef.h>
#include <stdint.h>

/**
 * @brief 排空队列时对每个被丢弃项调用的回收函数。
 * @param[in] item 即将失去的队列项副本，回调返回后不再有效。
 * @param[in] arg 调用者为回收函数提供的上下文。
 * @note 回调在临界区外执行，可安全归还内存池块或写入统计。
 */
typedef void (*message_queue_drop_fn)(const void *item, void *arg);

/** @brief 单项描述符的最大字节数，排空接口用固定栈缓冲保存被移除项。 */
enum {
    MESSAGE_QUEUE_ITEM_MAX = 128U
};

/** @brief 队列运行状态，计数器用于定位长期积压和溢出。 */
typedef struct {
    uint32_t capacity;    /**< 可用项数。 */
    uint32_t used;        /**< 当前占用项数。 */
    uint32_t high_water;  /**< 启动以来达到的最大占用数。 */
    uint32_t full_count;  /**< 入队失败的累计次数。 */
    uint32_t empty_count; /**< 取空返回的累计次数。 */
} message_queue_stats_t;

/** @brief 队列控制块，调用方提供连续存储，队列对象本身不得在运行中搬移。 */
typedef struct {
    uint8_t *memory;      /**< 调用方静态存储的首地址，容量至少为 item_bytes × capacity。 */
    size_t item_bytes;    /**< 单个槽位字节数，初始化后不变。 */
    uint32_t capacity;    /**< 槽位数量，允许全部同时使用。 */
    uint32_t head;        /**< 下一个读取位置。 */
    uint32_t tail;        /**< 下一个写入位置。 */
    uint32_t used;        /**< 当前占用项数。 */
    uint32_t high_water;  /**< 历史最大占用数。 */
    uint32_t full_count;  /**< 队满拒绝次数。 */
    uint32_t empty_count; /**< 队空取出次数。 */
} message_queue_t;

/**
 * @brief 用调用方静态存储初始化队列。
 * @param[out] q 未发布的队列对象。
 * @param[in] mem 容量不少于 item_bytes × count 的连续缓冲区。
 * @param[in] item_bytes 单项字节数，必须大于零。
 * @param[in] count 队列容量，必须大于零且乘法不溢出。
 * @retval OK 队列已清空并可使用。
 * @retval EINVAL 参数为空、容量为零、单项超过 MESSAGE_QUEUE_ITEM_MAX 或乘积溢出。
 * @note 初始化阶段不得被其它上下文并发访问；本函数调用 os_lock()。
 */
status_t message_queue_init(message_queue_t *q, void *mem, size_t item_bytes, uint32_t count);

/**
 * @brief 把一项复制到队尾。
 * @param[in,out] q 已初始化队列。
 * @param[in] item 至少可读 item_bytes 字节，与队列内部存储不重叠。
 * @retval OK 已复制一项。
 * @retval EBUSY 队列已满，原内容保持不变。
 * @retval EINVAL 参数为空。
 * @note 任务上下文接口；临界区只覆盖一次定长复制和索引更新。
 */
status_t message_queue_put(message_queue_t *q, const void *item);

/**
 * @brief 中断上下文向队尾复制一项。
 * @param[in,out] q 已初始化队列。
 * @param[in] item 至少可读 item_bytes 字节的源项。
 * @return 与 message_queue_put() 相同，但必须满足目标内核的 ISR 调用约束。
 * @note 非阻塞；队列满返回 EBUSY，由 ISR 记录丢失并唤醒工作单元，不在 ISR 重试。
 */
status_t message_queue_put_isr(message_queue_t *q, const void *item);

/**
 * @brief 取出队首项并把槽位归还队列。
 * @param[in,out] q 已初始化队列。
 * @param[out] out 至少可写 item_bytes 字节的接收区，空队列时保持不变。
 * @retval OK 已取得一项。
 * @retval EAGAIN 队列为空。
 * @retval EINVAL 参数为空。
 * @note 只有指定消费者调用；多个消费者会改变取出顺序，需由上层额外串行化。
 */
status_t message_queue_get(message_queue_t *q, void *out);

/**
 * @brief 读取当前占用项数，不阻塞也不修改队列。
 * @param[in] q 已初始化队列。
 * @param[out] out 占用数快照；退出后该值可能因并发生产而变化。
 * @note 空队列时 `*out` 为 0；`q` 为空时不修改输出。
 */
void message_queue_count(const message_queue_t *q, uint32_t *out);

/**
 * @brief 停止生产后逐项取出并调用回收函数。
 * @param[in,out] q 已初始化队列。
 * @param[in] drop 每个被丢弃项的回收函数，可为空表示仅清空。
 * @param[in] arg 原样传给回收函数的上下文。
 * @retval OK 队列已清空。
 * @retval EINVAL 队列对象为空。
 * @note 回收回调在临界区外执行；调用前必须停止其它生产者和消费者，否则同一项可能被
 *       其它消费者取走。回调返回后队列仍可继续使用。
 */
status_t message_queue_drain(message_queue_t *q, message_queue_drop_fn drop, void *arg);

/**
 * @brief 读取队列容量、占用、高水位和错误计数。
 * @param[in] q 已初始化队列。
 * @param[out] out 统计快照。
 * @note 统计计数只在对应操作发生时更新，读取本身不加锁，允许近似快照。
 */
void message_queue_stats(const message_queue_t *q, message_queue_stats_t *out);

#endif
