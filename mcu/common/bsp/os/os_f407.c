/**
 * @file os_f407.c
 * @brief F407 裸机临界区适配
 * @details 使用 PRIMASK 保存/恢复实现单核嵌套临界区，唤醒位用原子读改写维护。
 *          本文件不放任何业务逻辑，后续接入 RTOS 时替换同名适配即可。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "device/os.h"

#include "main.h"

/** @brief 主循环尚未领取的唤醒位图，所有写入均在临界区内完成。 */
static volatile uint32_t s_wake_flags;

/**
 * @brief 保存当前 PRIMASK 并屏蔽可屏蔽中断。
 * @return 进入前的 PRIMASK 值，退出时原样恢复以支持嵌套调用。
 * @note 仅 F407 构建提供；主机测试由 tests/fakes/os_host.c 替代。
 */
uint32_t os_lock(void)
{
    uint32_t key = __get_PRIMASK();

    __disable_irq();
    return key;
}

/**
 * @brief 按调用方保存的值恢复中断屏蔽状态。
 * @param[in] key os_lock() 的返回值。
 * @note 不主动开中断，避免破坏外层临界区。
 */
void os_unlock(uint32_t key)
{
    __set_PRIMASK(key);
}

/**
 * @brief 在关中断保护下累计 ISR 或任务投递的唤醒位。
 * @param[in] flags 需要置位的事件掩码。
 * @note 可在 ISR 调用；位图只增不减，等待者在任务上下文调用 os_take_wake() 清零。
 */
void os_wake_isr(uint32_t flags)
{
    uint32_t key = os_lock();

    s_wake_flags |= flags;
    os_unlock(key);
}

/**
 * @brief 读取并清除累计唤醒位，返回本次观察到的事件快照。
 * @return 读取前的唤醒位图；没有事件时返回零。
 * @note 丢失读取与清除之间的新事件是不可能的，因为整个过程在临界区内完成。
 */
uint32_t os_take_wake(void)
{
    uint32_t key   = os_lock();
    uint32_t flags = s_wake_flags;

    s_wake_flags = 0U;
    os_unlock(key);
    return flags;
}
