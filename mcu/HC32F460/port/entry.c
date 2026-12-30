/**
 *******************************************************************************
 * @file  entry.c
 * @brief HC32F460 采集应用入口和芯片上电配置。
 @verbatim
   Change Logs:
   Date             Author          Notes
   2022-03-31       CDT             First version
 @endverbatim
 *******************************************************************************
 * Copyright (C) 2022-2025, Xiaohua Semiconductor Co., Ltd. All rights reserved.
 *
 * This software component is licensed by XHSC under BSD 3-Clause license
 * (the "License"); You may not use this file except in compliance with the
 * License. You may obtain a copy of the License at:
 *                    opensource.org/licenses/BSD-3-Clause
 *
 *******************************************************************************
 */

/*******************************************************************************
 * Include files
 ******************************************************************************/
#include "main.h"
#include "acq_app.h"
#include "update.h"

#if ACQ_OTA && !defined(ACQ_BOOT)
__attribute__((section("APP_TAG"), used)) const uint32_t app_tag[3] = {FW_TARGET, FW_APP, FW_ABI};
#else
/**
 * @brief ICG parameters configuration
 */
/* The ICG area filled with default value, Please modify this value required */
// clang-format off
#if defined(__ARMCC_VERSION) && (__ARMCC_VERSION >= 6010050)
const uint32_t u32ICG[] __attribute__((section(".ARM.__at_0x400"))) =
#elif defined(__GNUC__) && !defined(__CC_ARM)
const uint32_t u32ICG[] __attribute__((section(".icg_sec"))) =
#elif defined(__CC_ARM)
const uint32_t u32ICG[] __attribute__((at(0x400))) =
#elif defined(__ICCARM__)
#pragma location = 0x400
__root static const uint32_t u32ICG[] =
#else
#error "unsupported compiler!!"
#endif
{
#if defined(ACQ_BOOT)
    FW_ICG, /* SWDT 硬件启动、独立 10 kHz、65536 周期、全窗口、休眠不停、超时复位。 */
#else
    0xFFFFFFFFUL,
#endif
    0xFFFFFFFFUL,
    0xFFFFFFFFUL,
    0xFFFFFFFFUL,
    0xFFFFFFFFUL,
    0xFFFFFFFFUL,
    0xFFFFFFFFUL,
    0xFFFFFFFFUL,
};
// clang-format on

#endif

#if defined(ACQ_BOOT)
#include "rescue.h"
/** @brief 切到应用栈后直接跳转，不再访问引导程序栈。 @param[in] sp 初始栈顶。 @param[in] pc Thumb 复位入口。 */
__attribute__((naked, noreturn)) static void launch(uint32_t sp, uint32_t pc)
{
    __asm volatile("msr msp, r0\n bx r1");
}

/** @brief 上电阶段只允许跳转到已检查的应用区。 @return 永不返回。 */
int32_t main(void)
{
    update_kick();
    const bool bootable = update_boot();
    update_kick();
    rescue_window(bootable);
    if (bootable) {
        update_kick();
        const uint32_t *vectors = (const uint32_t *)FW_APP;
        SCB->VTOR               = FW_APP;
        __DSB();
        __ISB();
        launch(vectors[0], vectors[1]);
    }
    for (;;) __WFI();
}
#else
/**
 * @brief 完成板级初始化后运行原采集应用，低功耗档在事件之间暂停 CPU。
 * @return 固件持续执行，不返回。
 */
int32_t main(void)
{
    board_init();
    acq_app_init();
    for (;;) {
        acq_app_step();
#if CONFIG_DEBUG_SHELL
        board_debug_uart_service();
#endif
#if ACQ_IDLE_WFI
        /* SysTick 最迟约 1 ms 唤醒，采样、DMA 和 PB0 捕获在浅睡期间持续运行。 */
#if CONFIG_DEBUG_SHELL
        if (!board_debug_uart_idle()) continue;
#endif
        if (!acq_app_can_sleep()) continue;
#endif
#if defined(ACQ_POWER_MATRIX)
        if (!board_power_idle() || !board_debug_uart_idle() || !acq_app_can_sleep()) continue;
#endif
#if ACQ_LOW_POWER || ACQ_IDLE_WFI || defined(ACQ_POWER_MATRIX)
        __DSB();
        __WFI();
#endif
    }
}
#endif
