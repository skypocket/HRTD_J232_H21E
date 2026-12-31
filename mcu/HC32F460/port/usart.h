/** @file usart.h @brief HC32 调试口的兼容边界，业务口独立使用 DMA。 */
#ifndef ACQ_HC32_USART_H
#define ACQ_HC32_USART_H
#include "main.h"
#include <stddef.h>
/**
 * @brief 按毫秒约束业务 UART 发送，结束或超时后释放 TX DMA。
 * @param[in] now_ms 当前系统毫秒数，使用无符号差判断超时。
 */
void acq_uart_tx_watchdog(uint32_t now_ms);
#if defined(ACQ_UART_TX_COMPARE)
/* 仅在低功耗台架的空闲帧边界切换。 */
typedef struct {
    uint32_t dma, irq_frames, dma_frames, errors, reloads, zero_count, addr_mismatch, count_mismatch;
} uart_tx_test_t;
extern volatile uart_tx_test_t uart_tx_test;
int uart_tx_select(unsigned dma);
#endif
#if CONFIG_DEBUG_SHELL
/** @brief 主循环从 USART3 接收环取一个字节，不等待中断。
 * @param[out] out 本次调用借用的非空单字节缓冲。
 * @return 有数据时写入并返回真，否则不改写输出。
 */
bool board_debug_read(uint8_t *out);
/** @brief 主循环提交一整段调试文本，非阻塞。
 * @param[in] data 非空字节区，提交后可立即复用。
 * @param[in] length 文本字节数。
 * @return 已复制到队列时为真。空间不足不入队，调用者可重试。
 */
bool board_debug_write(const uint8_t *data, size_t length);
#endif
#endif
