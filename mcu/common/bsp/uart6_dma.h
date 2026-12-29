/**
 * @file uart6_dma.h
 * @brief 采集主控与 H21E 之间的 UART DMA 字节流
 * @details F407 使用 USART6，HC32F460 使用 USART1。两板共用有界接收和整帧发送接口。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#ifndef UART6_DMA_H
#define UART6_DMA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    UART6_RX_IDLE,
    UART6_RX_DATA,
    UART6_RX_GAP
} uart6_rx_result_t;

/**
 * @brief 用生成的 UART 和 DMA 配置启动循环接收。
 * @return 循环接收已启动为 true。
 * @note 板级时钟就绪后由主线程调用一次。F407 需先初始化 USART6，HC32 使用 USART1。
 */
bool uart6_dma_start(void);

/**
 * @brief 复制连续接收字节并在复制后检查环覆盖。
 * @param[out] bytes 调用者持有的输出区。
 * @param[in] capacity 可写容量，建议按主循环预算限制。
 * @param[out] length 成功交付的字节数，非 DATA 时为零。
 * @return 有可用数据、等待或检测到缺口。
 * @note 仅主线程调用。若复制期间发生覆盖，输出区可能部分写入，调用者须忽略该批。
 */
uart6_rx_result_t uart6_dma_read(uint8_t *bytes, size_t capacity, size_t *length);

/**
 * @brief 将完整 UART 帧复制到板级缓冲并提交给 DMA。
 * @param[in] bytes 完整字节序列，调用返回后可复用。
 * @param[in] length 字节数，最大为 H21E_UART_FRAME_MAX。
 * @return DMA 成功受理为 true。上一帧未线排空时返回 false。
 * @note 主线程独占调用，发送缓冲在硬件完成前不可复用。
 */
bool uart6_dma_send(const uint8_t *bytes, size_t length);

#endif
