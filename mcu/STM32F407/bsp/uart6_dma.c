/**
 * @file uart6_dma.c
 * @brief STM32F407 USART6 HAL 循环 RX 与普通 TX DMA
 * @details DMA 环和发送缓存位于普通 SRAM。读取侧根据半区代数和 NDTR 排除跨圈读错。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "uart6_dma.h"

#include "h21e_wire.h"
#include "usart.h"
#include <string.h>

enum {
    RX_CAPACITY   = 1024U,
    RX_HALF       = RX_CAPACITY / 2U,
    RX_INDEX_MASK = RX_CAPACITY - 1U
};

/** @brief DMA RX 缓冲。CPU 仅在确认该范围未被覆盖时交付字节。 */
static volatile uint8_t s_rx[RX_CAPACITY];
/** @brief DMA TX 专用缓存，由 HAL UART TC 释放。 */
static uint8_t s_tx[H21E_UART_FRAME_MAX];
static volatile uint32_t s_half_count; /**< HAL 的 HT/TC 事件递增。 */
static volatile bool s_rx_error;       /**< RX 中断异常，通知主线程重新装载。 */
static uint32_t s_consumed;            /**< 主线程已消费的线性字节数。 */

/**
 * @brief 清除旧游标，再交由 HAL 启动带空闲事件的循环 DMA。
 * @return 循环接收已启动为 true。
 */
bool uart6_dma_start(void)
{
    s_half_count = 0U;
    s_consumed   = 0U;
    s_rx_error   = false;

    if (HAL_UARTEx_ReceiveToIdle_DMA(&huart6, (uint8_t *)(uintptr_t)s_rx, RX_CAPACITY) != HAL_OK) {
        s_rx_error = true;
        return false;
    }

    return true;
}

/**
 * @brief 通过 HT/TC 的交替顺序验证每个半区边界，IDLE 仅唤醒读取侧。
 * @param[in] uart HAL 事件所属串口。
 * @param[in] position HAL 事件位置，TC 时为环容量。
 */
void HAL_UARTEx_RxEventCallback(UART_HandleTypeDef *uart, uint16_t position)
{
    if (uart != &huart6) {
        return;
    }

    const HAL_UART_RxEventTypeTypeDef event = HAL_UARTEx_GetRxEventType(uart);

    if (event == HAL_UART_RXEVENT_IDLE) {
        return;
    }

    bool first_half                            = (s_half_count & 1U) == 0U;
    uint16_t expected                          = first_half ? RX_HALF : RX_CAPACITY;
    HAL_UART_RxEventTypeTypeDef expected_event = first_half ? HAL_UART_RXEVENT_HT : HAL_UART_RXEVENT_TC;

    if (position == expected && event == expected_event) {
        ++s_half_count;
    } else {
        s_rx_error = true;
    }
}

/**
 * @brief 锁存 USART6 线错误或 DMA 异常，恢复动作交给主循环。
 * @param[in] uart HAL 报告错误的串口句柄。
 */
void HAL_UART_ErrorCallback(UART_HandleTypeDef *uart)
{
    if (uart == &huart6) {
        s_rx_error = true;
    }
}

/**
 * @brief 合成已完成半区和所在半区的实时偏移。
 * @param[out] cursor 与产生半区序号一致的线性写游标。
 * @return DMA 和回调快照处于同一半区时为 true。
 */
static bool read_cursor(uint32_t *cursor)
{
    uint32_t half_before = s_half_count;
    uint32_t remaining   = __HAL_DMA_GET_COUNTER(huart6.hdmarx);
    uint32_t half_after  = s_half_count;
    uint32_t offset      = (RX_CAPACITY - remaining) & RX_INDEX_MASK;

    if (remaining > RX_CAPACITY || half_before != half_after ||
        (offset / RX_HALF) != (half_before & 1U)) {
        return false;
    }

    *cursor = half_before * RX_HALF + offset % RX_HALF;
    return true;
}

/**
 * @brief 停止并重启接收方向，避免错误状态下把环内残字节拼进下一条记录。
 * @return 通知上层丢弃 UART 残帧。
 */
static uart6_rx_result_t recover_rx(void)
{
    if (HAL_UART_AbortReceive(&huart6) == HAL_OK && uart6_dma_start()) {
        return UART6_RX_GAP;
    }

    s_rx_error = true;
    return UART6_RX_GAP;
}

/**
 * @brief 选定当前可读字节，先复制到调用者缓冲，再确认复制期间 DMA 未覆盖。
 * @param[out] bytes 暂存缓冲，非 DATA 时其中内容无效。
 * @param[in] capacity 本次步骤最多复制的字节数。
 * @param[out] length 交付长度。
 * @return DATA 代表快照验证通过，GAP 代表输入序列不连续。
 */
uart6_rx_result_t uart6_dma_read(uint8_t *bytes, size_t capacity, size_t *length)
{
    uint32_t cursor = 0U;

    *length = 0U;
    if (s_rx_error) {
        return recover_rx();
    }

    if (!read_cursor(&cursor)) {
        return UART6_RX_IDLE;
    }

    uint32_t available = cursor - s_consumed;

    if (available >= RX_CAPACITY) {
        s_consumed = cursor;
        return UART6_RX_GAP;
    }

    size_t count = capacity < available ? capacity : available;

    if (count == 0U) {
        return UART6_RX_IDLE;
    }

    for (size_t i = 0U; i < count; ++i) {
        bytes[i] = s_rx[(s_consumed + i) & RX_INDEX_MASK];
    }

    if (!read_cursor(&cursor)) {
        return UART6_RX_IDLE;
    }

    if (s_rx_error || cursor - s_consumed >= RX_CAPACITY) {
        s_consumed = cursor;
        return UART6_RX_GAP;
    }

    s_consumed += count;
    *length = count;
    return UART6_RX_DATA;
}

/**
 * @brief HAL 只有在线排空后重新进入 READY，因此连续提交不会交叉覆写 DMA 缓冲。
 * @param[in] bytes 完整字节序列，调用返回后可复用。
 * @param[in] length 字节数，最大为 H21E_UART_FRAME_MAX。
 * @return DMA 成功受理为 true。上一帧未线排空时返回 false。
 */
bool uart6_dma_send(const uint8_t *bytes, size_t length)
{
    if (length == 0U || length > sizeof(s_tx) || huart6.gState != HAL_UART_STATE_READY) {
        return false;
    }

    memcpy(s_tx, bytes, length);
    return HAL_UART_Transmit_DMA(&huart6, s_tx, (uint16_t)length) == HAL_OK;
}
