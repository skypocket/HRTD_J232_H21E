/**
 * @file main.h
 * @brief 主机测试用 GPIO 替身
 * @details 为 H21E 板级适配提供握手、复位和延时接口。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#ifndef TEST_HAL_GPIO_H
#define TEST_HAL_GPIO_H

#include <stdint.h>

typedef enum {
    GPIO_PIN_RESET,
    GPIO_PIN_SET
} GPIO_PinState;

enum {
    H21E_WAKE_GPIO_Port  = 1U,
    H21E_WAKE_Pin        = 2U,
    H21E_READY_GPIO_Port = 1U,
    H21E_READY_Pin       = 4U,
    H21E_NRST_GPIO_Port  = 2U,
    H21E_NRST_Pin        = 8U
};

/**
 * @brief 模拟 MCU 写入唤醒引脚。
 * @param[in] port 引脚所在端口。
 * @param[in] pin 唤醒脚的掩码。
 * @param[in] value 新的输出电平。
 */
void HAL_GPIO_WritePin(uint16_t port, uint16_t pin, GPIO_PinState value);

/**
 * @brief 返回模拟模组 READY 电平。
 * @param[in] port 模组就绪脚的端口。
 * @param[in] pin 模组就绪脚的掩码。
 * @return 模拟输入电平。
 */
GPIO_PinState HAL_GPIO_ReadPin(uint16_t port, uint16_t pin);

/** @brief 推进测试时钟，模拟复位脉宽。 @param[in] ms 毫秒数。 */
void HAL_Delay(uint32_t ms);

#endif
