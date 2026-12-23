/** @file usart.h @brief HC32 调试口的兼容边界，业务口独立使用 DMA。 */
#ifndef ACQ_HC32_USART_H
#define ACQ_HC32_USART_H
#include "main.h"
/** @brief 按毫秒约束业务 UART 发送，结束或超时后释放 TX DMA。 */
void acq_uart_tx_watchdog(uint32_t now_ms);
#if CONFIG_DEBUG_SHELL
#define HAL_OK 0
/** @brief 保留给共享 Shell 的兼容参数，收发均由 USART3 实现。 */
extern uint8_t huart1;
/** @brief 从调试口非阻塞读取；无字节或错误时返回非零。 */
int HAL_UART_Receive(uint8_t *port,uint8_t *out,uint16_t n,uint32_t timeout);
/** @brief 非阻塞提交调试文本，队列满时返回非零。 */
int HAL_UART_Transmit(uint8_t *port,uint8_t *data,uint16_t n,uint32_t timeout);
#endif
#endif
