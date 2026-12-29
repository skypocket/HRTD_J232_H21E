/**
 * @file acq_board.h
 * @brief 采集主循环的板级节拍、状态灯和调试串口接口。
 * @details 时钟和 GPIO 初始化后调用。F407 使用生成的 HAL，HC32 使用板载 USART3 队列。
 */
#ifndef ACQ_BOARD_H
#define ACQ_BOARD_H

#include "main.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** @brief 取板级节拍，调用者用无符号差计算经过时间。 @return 自启动以来的毫秒数。 */
static inline uint32_t acq_board_now_ms(void)
{
    return HAL_GetTick();
}

/** @brief 主循环更新状态灯，低功耗板级实现可忽略。 @param[in] lit 为真时点亮。 */
static inline void acq_board_led(bool lit)
{
    HAL_GPIO_WritePin(STATUS_LED_GPIO_Port, STATUS_LED_Pin, lit ? GPIO_PIN_SET : GPIO_PIN_RESET);
}

/** @brief 初始化异常时转入板级停机流程，不返回主循环。 */
static inline void acq_board_fatal(void)
{
    Error_Handler();
}

#if CONFIG_DEBUG_SHELL
#include "usart.h"
#if !defined(HC32F460)
/**
 * @brief 主循环轮询 F407 调试串口，零超时。
 * @param[out] out 非空单字节缓冲，仅在本次调用中借用。
 * @return 收到一个字节时为真。
 */
static inline bool board_debug_read(uint8_t *out)
{
    return out != NULL && HAL_UART_Receive(&huart1, out, 1U, 0U) == HAL_OK;
}

/**
 * @brief 仅在 F407 主循环同步发送调试文本，超时上限为 100 ms。
 * @param[in] data 本次调用借用的非空文本，HAL 发送接口不改写。
 * @param[in] length 字节数，超出 HAL 的 16 位长度时拒绝发送。
 * @return 完整发送成功时为真，超时可能已发送部分字节。
 */
static inline bool board_debug_write(const uint8_t *data, size_t length)
{
    return data != NULL && length <= UINT16_MAX &&
           HAL_UART_Transmit(&huart1, (uint8_t *)(uintptr_t)data, (uint16_t)length, 100U) == HAL_OK;
}
#endif
#endif
#endif
