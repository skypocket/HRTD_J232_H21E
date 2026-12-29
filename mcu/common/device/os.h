/**
 * @file os.h
 * @brief 裸机临界区与事件唤醒适配接口
 * @details 队列、内存池和设备的元数据通过本接口获得一致性；F407 上由关中断实现，
 *          主机测试由测试替身实现，业务模块不直接操作 PRIMASK 或仿真 OS。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#ifndef HRTD_J232_OS_H
#define HRTD_J232_OS_H

#include <stdint.h>

/**
 * @brief 进入受保护区间并返回恢复所需的中断屏蔽快照。
 * @return 进入前的临界区状态，必须原样传给 os_unlock()。
 * @note 只用于单核任务与中断共享的短临界区；不得在临界区内等待或调用可能睡眠的函数。
 */
uint32_t os_lock(void);

/**
 * @brief 恢复 os_lock() 保存的中断状态，允许嵌套调用按逆序退出。
 * @param[in] key os_lock() 返回值。
 */
void os_unlock(uint32_t key);

/**
 * @brief 向空闲循环投递唤醒事件位，可由 ISR 调用。
 * @param[in] flags 置位的等待事件，调用方约定具体位定义。
 * @note 只记录事件，不在 ISR 中执行等待者回调。
 */
void os_wake_isr(uint32_t flags);

/**
 * @brief 返回自上次读取后累计的唤醒事件并清除对应位。
 * @return 事件位图；仅在临界区内更新，主循环据此决定是否继续处理业务。
 */
uint32_t os_take_wake(void);

#endif
