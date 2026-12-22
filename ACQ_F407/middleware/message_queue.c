/**
 * @file message_queue.c
 * @brief 固定项长环形数组队列实现
 * @details 读写指针和项数在同一临界区内更新，复制项时屏蔽生产者和中断，
 *          保证消费者不会复制到半写入项，也不会因容量回绕丢项。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "message_queue.h"

#include "device/os.h"

#include <stdbool.h>
#include <string.h>

/**
 * @brief 计算环形下标的下一个位置并在尾部回绕。
 * @param[in] index 当前合法下标。
 * @param[in] capacity 队列容量，必须大于零。
 * @return 下一个合法下标；到达容量时回到零。
 * @note 纯函数，调用方必须确保 index 小于 capacity。
 */
static uint32_t next_index(uint32_t index, uint32_t capacity)
{
    ++index;
    return index == capacity ? 0U : index;
}

/**
 * @brief 在已进入临界区的调用方上下文中执行入队。
 * @param[in,out] q 已初始化的队列。
 * @param[in] item 源项。
 * @return 入队结果；满队返回 EBUSY，不复制也不改变尾部位置。
 * @note 调用方必须已经持有 os_lock()，本函数不嵌套加锁，避免破坏保存的中断状态。
 */
static status_t put_locked(message_queue_t *q, const void *item)
{
    if (q->used == q->capacity) {
        ++q->full_count;
        return EBUSY;
    }

    memcpy(q->memory + (size_t)q->tail * q->item_bytes, item, q->item_bytes);
    q->tail = next_index(q->tail, q->capacity);
    ++q->used;
    if (q->used > q->high_water) {
        q->high_water = q->used;
    }

    return OK;
}

/**
 * @brief 检查队列参数并清零所有运行状态。
 * @param[in,out] q 目标对象。
 * @param[in] mem 调用方存储。
 * @param[in] item_bytes 单项字节数。
 * @param[in] count 容量。
 * @return 参数合法为 OK，否则为 EINVAL。
 * @note 初始化时清空计数，保留调用方缓冲区内容不变。
 */
status_t message_queue_init(message_queue_t *q, void *mem, size_t item_bytes, uint32_t count)
{
    if (q == NULL || mem == NULL || item_bytes == 0U ||
        item_bytes > MESSAGE_QUEUE_ITEM_MAX || count == 0U ||
        item_bytes > SIZE_MAX / count) {
        return EINVAL;
    }

    *q = (message_queue_t) {
        .memory = (uint8_t *)mem,
        .item_bytes = item_bytes,
        .capacity = count
    };
    return OK;
}

/**
 * @brief 从任务上下文入队一项。
 * @param[in,out] q 队列。
 * @param[in] item 源项。
 * @return OK 成功；EBUSY 队满；EINVAL 空参数。
 * @note 临界区内完成整个复制；调用方不得传入与队列内部存储重叠的项。
 */
status_t message_queue_put(message_queue_t *q, const void *item)
{
    if (q == NULL || item == NULL) {
        return EINVAL;
    }

    uint32_t key = os_lock();
    status_t status = put_locked(q, item);

    os_unlock(key);
    return status;
}

/**
 * @brief 从 ISR 入队一项。
 * @param[in,out] q 队列。
 * @param[in] item 源项。
 * @return 与任务入队相同；实现只使用临界区，不触发调度。
 * @note ISR 调用方应使用固定的短项，并在 EBUSY 时增加自己的丢失计数。
 */
status_t message_queue_put_isr(message_queue_t *q, const void *item)
{
    if (q == NULL || item == NULL) {
        return EINVAL;
    }

    uint32_t key = os_lock();
    status_t status = put_locked(q, item);

    os_unlock(key);
    return status;
}

/**
 * @brief 取出队首项并释放其槽位。
 * @param[in,out] q 队列。
 * @param[out] out 接收区。
 * @return OK 成功；EAGAIN 空队列；EINVAL 空参数。
 * @note 仅任务上下文使用；空队列时 out 保持不变。
 */
status_t message_queue_get(message_queue_t *q, void *out)
{
    if (q == NULL || out == NULL) {
        return EINVAL;
    }

    uint32_t key = os_lock();

    if (q->used == 0U) {
        ++q->empty_count;
        os_unlock(key);
        return EAGAIN;
    }

    memcpy(out, q->memory + (size_t)q->head * q->item_bytes, q->item_bytes);
    q->head = next_index(q->head, q->capacity);
    --q->used;
    os_unlock(key);
    return OK;
}

/**
 * @brief 读取占用项数快照。
 * @param[in] q 队列。
 * @param[out] out 占用数；参数为空时不修改。
 * @note 读取值在返回后可能变化，不能作为后续无锁操作的依据。
 */
void message_queue_count(const message_queue_t *q, uint32_t *out)
{
    if (q == NULL || out == NULL) {
        return;
    }

    uint32_t key = os_lock();

    *out = q->used;
    os_unlock(key);
}

/**
 * @brief 清空队列，并在临界区外逐项回收资源。
 * @param[in,out] q 队列。
 * @param[in] drop 回收函数，可为空。
 * @param[in] arg 回收上下文。
 * @return OK 或 EINVAL。
 * @note 每次取出仍在同一临界区内完成复制和计数递减，回调在解锁后执行，因此回调内
 *       可以调用内存池等其它临界区接口。调用者必须已停止其它生产者。
 */
status_t message_queue_drain(message_queue_t *q, message_queue_drop_fn drop, void *arg)
{
    if (q == NULL) {
        return EINVAL;
    }

    for (;;) {
        uint8_t item[MESSAGE_QUEUE_ITEM_MAX];
        uint32_t key = os_lock();
        bool present = q->used != 0U;

        if (present) {
            memcpy(item, q->memory + (size_t)q->head * q->item_bytes, q->item_bytes);
            q->head = next_index(q->head, q->capacity);
            --q->used;
        }

        os_unlock(key);
        if (!present) {
            return OK;
        }

        if (drop != NULL) {
            drop(item, arg);
        }
    }
}

/**
 * @brief 读取队列统计快照。
 * @param[in] q 队列。
 * @param[out] out 统计；参数为空时不修改。
 * @note 读取不加锁，只用于诊断；调用者不得据此推断某一项一定仍在队列中。
 */
void message_queue_stats(const message_queue_t *q, message_queue_stats_t *out)
{
    if (q == NULL || out == NULL) {
        return;
    }

    out->capacity = q->capacity;
    out->used = q->used;
    out->high_water = q->high_water;
    out->full_count = q->full_count;
    out->empty_count = q->empty_count;
}
