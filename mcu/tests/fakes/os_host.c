/**
 * @file os_host.c
 * @brief 主机测试用临界区替身
 * @details 主机为单线程测试，用调用深度发现未成对加解锁；不模拟抢占，但能捕获
 *          业务代码在临界区内错误嵌套或遗漏恢复的情况。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "device/os.h"

#include <assert.h>

/** @brief 当前嵌套深度，测试结束时必须回到零。 */
static uint32_t s_lock_depth;
/** @brief 待测试读取的唤醒位。 */
static uint32_t s_wake;

/**
 * @brief 记录进入临界区并返回深度快照。
 * @return 进入前的嵌套深度。
 * @note 仅测试程序使用；不提供真实中断屏蔽。
 */
uint32_t os_lock(void)
{
    uint32_t saved = s_lock_depth;

    ++s_lock_depth;
    return saved;
}

/**
 * @brief 校验解锁顺序并恢复嵌套深度。
 * @param[in] key os_lock() 返回值。
 * @note 主机测试若发现不配对会立即终止，便于定位临界区泄漏。
 */
void os_unlock(uint32_t key)
{
    assert(s_lock_depth == key + 1U);
    s_lock_depth = key;
}

/**
 * @brief 模拟中断唤醒，只记录事件位。
 * @param[in] flags 需要置位的事件。
 */
void os_wake_isr(uint32_t flags)
{
    uint32_t key = os_lock();

    s_wake |= flags;
    os_unlock(key);
}

/**
 * @brief 读取并清除测试事件位。
 * @return 读取前的位图。
 */
uint32_t os_take_wake(void)
{
    uint32_t key   = os_lock();
    uint32_t flags = s_wake;

    s_wake = 0U;
    os_unlock(key);
    return flags;
}
