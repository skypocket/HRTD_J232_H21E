/**
 * @file acq_app.h
 * @brief 两款主控共用的采集应用入口
 * @details 由板级主入口调用，隔离外设初始化与业务步骤。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#ifndef ACQ_APP_H
#define ACQ_APP_H

/**
 * @brief 启动已由 CubeMX 初始化的采样外设和应用状态。
 * @note 从 HAL 与 MX 外设初始化完成后的主线程调用一次。
 */
void acq_app_init(void);

/**
 * @brief 单步排空采样半区并推进一次故障录波。
 * @note 由生成的主循环紧密调用，每轮执行有界工作量。
 */
void acq_app_step(void);
#if ACQ_BENCH_IDLE || defined(ACQ_POWER_MATRIX)
#include <stdbool.h>
/** 主循环在冻结主窗或服务长连接期间持续运行。 */
bool acq_app_can_sleep(void);
#endif

#endif
