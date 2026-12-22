/**
 * @file mcu_h21e.c
 * @brief F407 上的 H21E UART 应用适配
 * @details 连接生成的 GPIO、USART6 HAL DMA 与共享 H21E UART 编解码。BOOT 清理上一运行期数据。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "mcu_h21e.h"
#include "main.h"
#include "uart6_dma.h"

enum {
    RX_BATCH = 96U,
    RX_QUEUE_DEPTH = 4U,
    WINDOW_ARGS_LEN = 13U,
    WINDOW_MAX_US = 1000000U,
    WINDOW_DIRS = 7U,
    UART_VERSION = 1U
};

static h21e_uart_rx_t s_parser;                        /**< 主线程拥有的 UART 解析状态。 */
static h21e_record_t s_rx_queue[RX_QUEUE_DEPTH];        /**< 已通过串口完整性校验的报告。 */
static size_t s_read_at;                                /**< 队列中最旧报告的索引。 */
static size_t s_count;                                  /**< 待取报告数。 */
static uint32_t s_window_id;                            /**< 模组当前运行期已提交的最大 ID。 */
static bool s_boot_seen;                                /**< 收到兼容 BOOT 后置位。 */
static bool s_wake;                                     /**< 已驱动 WAKE 进入唤醒。 */
static volatile uint32_t s_drop_count;                  /**< 队列满时被丢弃的报告数。 */
static volatile uint32_t s_gap_count;                   /**< USART6 接收流缺口次数。 */
static volatile h21e_record_t s_last_control;           /**< 最近控制报告，便于调试器追踪握手。 */

/** @brief 写入四字节小端字段。 @param[out] bytes 可写四个字节。 @param[in] value 字段值。 */
static void write_le32(uint8_t *bytes, uint32_t value)
{
    for (unsigned int i = 0U; i < 4U; ++i) {
        bytes[i] = (uint8_t)(value >> (i * 8U));
    }
}

/** @brief 启动常收，UART 初始化错误时保留采样主循环并由字节驱动重试。 */
void mcu_h21e_init(void)
{
    if (!uart6_dma_start()) {
        ++s_gap_count;
    }
}

/** @brief 使用生成的 WAKE 引脚，休眠后应用仍可读异步模组报告。 */
void mcu_h21e_wake(bool awake)
{
    HAL_GPIO_WritePin(H21E_WAKE_GPIO_Port, H21E_WAKE_Pin, awake ? GPIO_PIN_SET : GPIO_PIN_RESET);
    s_wake = awake;
}

/**
 * @brief 对照 UART 方向和固定长度限制进入接收队列的记录。
 * @param[in] record 已通过版本、长度及 CRC 校验的候选报告。
 * @return 支持的模组上报为 true。
 */
static bool valid_report(const h21e_record_t *record)
{
    switch (record->type) {
        case H21E_BOOT:
            return record->token == 0U && record->length == 1U;
        case H21E_LINK_STATE:
            return record->token == 0U && record->length == 6U;
        case H21E_RX_OVERRUN:
            return record->token == 0U && record->length == 8U;
        case H21E_WINDOW_STATE:
            return record->length == 6U;
        case H21E_TX_RESULT:
            return record->token != 0U && record->length == 2U;
        case H21E_DATA_RX:
            return record->token == 0U && record->length >= H21E_RX_HEADER + H21E_BUSINESS_MIN &&
                   record->length <= H21E_RX_HEADER + H21E_BUSINESS_MAX &&
                   (uint32_t)record->length - H21E_RX_HEADER ==
                   ((uint32_t)record->payload[6] | ((uint32_t)record->payload[7] << 8));
        case H21E_COMPACT_RX:
            return record->token == 0U && (record->length == 28U || record->length == 48U ||
                   record->length == 52U || record->length == 68U || record->length == 84U);
        default:
            return false;
    }
}

/**
 * @brief BOOT 抢先撤销旧运行期队列和窗口 ID，普通报告按 FIFO 顺序交付。
 * @param[in] record 解包后的单条候选报告。
 */
static void publish_report(const h21e_record_t *record)
{
    if (!valid_report(record)) {
        return;
    }

    if (record->type == H21E_BOOT) {
        s_boot_seen = record->payload[0] == UART_VERSION;
        s_window_id = 0U;
        s_count = 0U;
        s_read_at = 0U;
    } else if (!s_boot_seen) {
        return;
    } else {
        /* 继续处理当前运行代的报告。 */
    }

    if (record->type != H21E_DATA_RX && record->type != H21E_COMPACT_RX) {
        s_last_control = *record;
    }

    if (s_count == RX_QUEUE_DEPTH) {
        ++s_drop_count;
        return;
    }

    size_t index = (s_read_at + s_count) % RX_QUEUE_DEPTH;

    s_rx_queue[index] = *record;
    ++s_count;
}

/**
 * @brief DMA 读失败或覆盖时清空 UART 解析器的残帧。
 * @note 每次最多解析 RX_BATCH 个新字节，避免连续 UART 流占用采样主循环。
 */
void mcu_h21e_step(void)
{
    uint8_t bytes[RX_BATCH];
    h21e_record_t record = { 0 };
    size_t count;
    uart6_rx_result_t result = uart6_dma_read(bytes, sizeof(bytes), &count);

    if (result == UART6_RX_GAP) {
        ++s_gap_count;
        h21e_uart_gap(&s_parser);
        return;
    }

    for (size_t i = 0U; i < count; ++i) {
        if (h21e_receive_uart(&s_parser, bytes[i], &record)) {
            publish_report(&record);
        }
    }
}

/**
 * @brief 先检查 BOOT 和实际 READY，再按线格式封装含新序号的窗口请求。
 * @param[in] window 相对时间窗以及所需方向。
 * @param[out] window_id 成功提交时回写序号。
 * @return UART DMA 接受请求时为 true。
 */
bool mcu_h21e_request_window(const mcu_h21e_window_t *window, uint32_t *window_id)
{
    if (!s_boot_seen || !s_wake || s_window_id == UINT32_MAX ||
        HAL_GPIO_ReadPin(H21E_READY_GPIO_Port, H21E_READY_Pin) != GPIO_PIN_SET ||
        window->open_after_us >= window->close_after_us ||
        window->close_after_us > WINDOW_MAX_US || (window->directions & ~WINDOW_DIRS) != 0U) {
        return false;
    }

    uint32_t next = s_window_id + 1U;
    h21e_record_t request = { .type = H21E_WINDOW_SET, .token = next, .length = WINDOW_ARGS_LEN };
    uint8_t frame[H21E_UART_FRAME_MAX];

    write_le32(request.payload, next);
    request.payload[4] = (uint8_t)window->directions;
    write_le32(request.payload + 5, window->open_after_us);
    write_le32(request.payload + 9, window->close_after_us);
    size_t length = h21e_encode_uart(&request, frame);

    if (!uart6_dma_send(frame, length)) {
        return false;
    }

    s_window_id = next;
    *window_id = next;
    return true;
}

/** @brief 复制一份独立报告再回收队列槽位。 */
bool mcu_h21e_take(h21e_record_t *record)
{
    if (s_count == 0U) {
        return false;
    }

    *record = s_rx_queue[s_read_at];
    s_read_at = (s_read_at + 1U) % RX_QUEUE_DEPTH;
    --s_count;
    return true;
}
