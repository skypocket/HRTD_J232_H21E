/**
 * @file h21e_fw_events.c
 * @brief SDK 回调事件的固定容量 FIFO
 * @details 在同一临界区提交元数据和字节，SDK 缓冲无需跨回调保持。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "h21e_fw_events.h"
#include "h21e_fw_role.h"
#include "soc_osal.h"

#include <stddef.h>
#include <string.h>

enum {
    EVENT_DEPTH = 12U
};

static h21e_fw_event_t s_events[EVENT_DEPTH]; /**< 经过复制且由应用任务消费的活动事件。 */
static size_t s_head;                         /**< 消费索引，OSAL 临界区保护。 */
static size_t s_used;                         /**< 待处理事件数，OSAL 临界区保护。 */
static uint32_t s_dropped;                    /**< 队满累计计数。 */

/**
 * @brief 覆盖固定头后复制实际正文，不读取 SDK 指针之外的字节。
 * @param[in] event 字段包含 SDK 状态、连接及实际载荷长度。
 * @param[in] data 事件载荷，长度为零时可以为空。
 * @return 成功排队为 true。队满时记录累计丢弃事件数。
 */
bool h21e_fw_event_post(const h21e_fw_event_t *event, const uint8_t *data)
{
    if (event == NULL || event->length > sizeof(event->data) || (event->length != 0U && data == NULL)) {
        return false;
    }

    unsigned int saved = osal_irq_lock();
    bool accepted      = s_used < EVENT_DEPTH;

    if (accepted) {
        h21e_fw_event_t *slot = &s_events[(s_head + s_used) % EVENT_DEPTH];

        memcpy(slot, event, offsetof(h21e_fw_event_t, data));
        if (event->length != 0U) {
            memcpy(slot->data, data, event->length);
        }

        ++s_used;
    } else {
        ++s_dropped;
    }

    osal_irq_restore(saved);
#if defined(CONFIG_HRTD_J232_ROLE_SERVER)
    h21e_fw_server_notify();
#endif
    return accepted;
}

/**
 * @brief 取得稳定副本后释放槽位，后续 SDK 可重复利用队列存储。
 * @param[out] event 成功时写入完整副本。
 * @return 队列存在事件时为 true。仅角色任务调用。
 */
bool h21e_fw_event_take(h21e_fw_event_t *event)
{
    if (event == NULL) {
        return false;
    }
    unsigned int saved = osal_irq_lock();
    bool present       = s_used != 0U;

    if (present) {
        *event = s_events[s_head];
        s_head = (s_head + 1U) % EVENT_DEPTH;
        --s_used;
    }

    osal_irq_restore(saved);
    return present;
}

#if defined(CONFIG_HRTD_J232_ROLE_SERVER)
/**
 * @brief 在队列锁下核对是否仍有事件需要 Server 处理。
 * @return 队列为空时为 true。
 */
bool h21e_fw_event_is_empty(void)
{
    unsigned int saved = osal_irq_lock();
    bool empty         = s_used == 0U;
    osal_irq_restore(saved);
    return empty;
}
#endif

/**
 * @brief 与回调使用同一中断锁，读取完整的丢弃计数。
 * @return 当前计数快照。
 */
uint32_t h21e_fw_event_dropped(void)
{
    unsigned int saved = osal_irq_lock();
    uint32_t dropped   = s_dropped;

    osal_irq_restore(saved);
    return dropped;
}
