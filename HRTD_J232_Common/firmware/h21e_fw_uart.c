/**
 * @file h21e_fw_uart.c
 * @brief H2821E 原始 DMA 串口板级接入
 * @details UART0 使用 SDK 板级引脚配置，RX 数据由 DMA 空闲事件发布给角色任务。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "h21e_fw_uart.h"
#include "h21e_fw_role.h"

#include "pinctrl.h"
#include "soc_osal.h"
#include "uart.h"

#include <string.h>

enum {
    RX_CAPACITY = 4096U
};

static uint8_t s_rx[RX_CAPACITY];             /**< SDK ISR 单生产者，角色任务单消费者。 */
static size_t s_head;                         /**< 下一个可消费字节的环内位置。 */
static size_t s_used;                         /**< 已发布字节数，受 OSAL 临界区保护。 */
static bool s_gap;                            /**< 溢出后通知解析器跳过断裂的记录。 */
static uint8_t s_tx[H21E_UART_FRAME_MAX];      /**< 提交 DMA 后保留到完成回调。 */
static volatile bool s_transmitting;         /**< 由任务置位，由 DMA 状态回调清零。 */

/** @brief H21E 控制口固定为 1,000,000 bit/s、8N1，与采集 MCU 的 USART6 匹配。 */
static const uart_attr_t s_uart_attr = {
    .baud_rate = CONFIG_HRTD_J232_UART_BAUD,
    .data_bits = UART_DATA_BIT_8,
    .stop_bits = UART_STOP_BIT_1,
    .parity = UART_PARITY_NONE
};

/**
 * @brief 把 SDK 空闲批次完整复制到事件环，队列溢出时记录缺口并丢弃本批。
 * @param[in] data SDK DMA 批次，回调退出后由 SDK 重用。
 * @param[in] length 本批有效字节数。
 * @return true 使 SDK 继续接收下一批。
 */
static bool enqueue_rx(uint8_t *data, uint32_t length)
{
    unsigned int saved = osal_irq_lock();

    if (length > RX_CAPACITY - s_used) {
        s_gap = true;
        s_used = 0U;
        s_head = 0U;
    } else {
        size_t tail = (s_head + s_used) % RX_CAPACITY;
        size_t first = length < RX_CAPACITY - tail ? length : RX_CAPACITY - tail;

        memcpy(s_rx + tail, data, first);
        memcpy(s_rx, data + first, length - first);
        s_used += length;
    }

    osal_irq_restore(saved);
#if defined(CONFIG_HRTD_J232_ROLE_SERVER)
    h21e_fw_server_notify();
#endif
    return true;
}

/**
 * @brief DMA 已经释放发送缓冲，后续任务仍确认 UART FIFO 可继续提交。
 * @param[in] data SDK 回送的提交缓冲。
 * @param[in] length SDK 报告的传输长度。
 * @param[in] result DMA 完成状态。
 */
static void finish_tx(uint8_t *data, uint16_t length, errcode_t result)
{
    (void)length;
    if (data == s_tx || result != ERRCODE_SUCC) {
        s_transmitting = false;
#if defined(CONFIG_HRTD_J232_ROLE_SERVER)
        h21e_fw_server_notify();
#endif
    }
}

#if defined(CONFIG_HRTD_J232_ROLE_SERVER)
/**
 * @brief 同步检查 DMA 发送完成、串口移位结束和接收环状态。
 * @return 无未处理字节、缺口或发送时为 true。
 */
bool h21e_fw_uart_can_sleep(void)
{
    unsigned int saved = osal_irq_lock();
    bool drained = s_used == 0U && !s_gap && !s_transmitting &&
                   !uapi_uart_has_pending_transmissions(UART_BUS_0) &&
                   uapi_uart_rx_fifo_is_empty(UART_BUS_0);
    osal_irq_restore(saved);
    return drained;
}
#endif

/**
 * @brief 独占 UART0，按配置初始化控制口并启动 DMA 接收。
 * @return 引脚复用、DMA 初始化和波特率设置均成功时为 true。
 * @note SDK 的 uapi_uart_dma_recv_raw_data() 内部固定按 1 Mbit/s 做
 *       uapi_uart_deinit + uapi_uart_init；必须先调用它，再写本模块属性，
 *       否则 115200 等配置会被其覆盖。这是此前 Shell 出现在 1 Mbit/s 的根因。
 *       Server 深睡恢复时须等待 SDK 重置 DMA 控制器后才重新调用。
 */
bool h21e_fw_uart_start(void)
{
    if (uapi_pin_set_mode(CONFIG_HRTD_J232_UART_TXD_PIN, HAL_PIO_UART_L0_TXD) != ERRCODE_SUCC ||
        uapi_pin_set_mode(CONFIG_HRTD_J232_UART_RXD_PIN, HAL_PIO_UART_L0_RXD) != ERRCODE_SUCC) {
        return false;
    }

    if (uapi_uart_dma_recv_raw_data(UART_BUS_0, enqueue_rx) != ERRCODE_SUCC) {
        return false;
    }

    if (uapi_pin_set_mode(CONFIG_HRTD_J232_UART_TXD_PIN, HAL_PIO_UART_L0_TXD) != ERRCODE_SUCC ||
        uapi_pin_set_mode(CONFIG_HRTD_J232_UART_RXD_PIN, HAL_PIO_UART_L0_RXD) != ERRCODE_SUCC) {
        return false;
    }

    return h21e_fw_uart_apply_attr();
}

/** @brief 在同一临界区发布缺口与字节推进，避免解析任务把溢出前后的记录拼接。 */
size_t h21e_fw_uart_take(uint8_t *out, size_t capacity, bool *gap)
{
    unsigned int saved = osal_irq_lock();
    size_t count = capacity < s_used ? capacity : s_used;
    size_t first = count < RX_CAPACITY - s_head ? count : RX_CAPACITY - s_head;

    *gap = s_gap;
    memcpy(out, s_rx + s_head, first);
    memcpy(out + first, s_rx, count - first);
    s_gap = false;
    s_head = (s_head + count) % RX_CAPACITY;
    s_used -= count;
    osal_irq_restore(saved);
    return count;
}

/** @brief 同一时刻最多提交一个 DMA 帧，避免触发 SDK 内部的二级缓存。 */
bool h21e_fw_uart_send(const h21e_record_t *record)
{
    if (s_transmitting || !uapi_uart_tx_fifo_is_empty(UART_BUS_0)) {
        return false;
    }

    size_t encoded = h21e_encode_uart(record, s_tx);

    if (encoded == 0U) {
        return false;
    }

    s_transmitting = true;
    if (uapi_uart_dma_send(UART_BUS_0, s_tx, (uint16_t)encoded, finish_tx) != ERRCODE_SUCC) {
        s_transmitting = false;
        return false;
    }

    return true;
}

/**
 * @brief 发送一段原始文本，绕过 H21E UART 记录封装。
 * @param[in] text 待发送文本。
 * @param[in] length 字节数。
 * @return 文本已交给 DMA 时为 true。
 * @note 等待上一笔 DMA/FIFO 空闲，最长约 100 ms；角色任务调用，不能由中断调用。
 */
bool h21e_fw_uart_send_text(const char *text, size_t length)
{
    if (text == NULL || length == 0U || length > sizeof(s_tx)) {
        return false;
    }

    unsigned int waited = 0U;

    while ((s_transmitting || !uapi_uart_tx_fifo_is_empty(UART_BUS_0)) && waited < 100U) {
        osal_msleep(1U);
        ++waited;
    }

    if (s_transmitting || !uapi_uart_tx_fifo_is_empty(UART_BUS_0)) {
        return false;
    }

    memcpy(s_tx, text, length);
    s_transmitting = true;
    if (uapi_uart_dma_send(UART_BUS_0, s_tx, (uint16_t)length, finish_tx) != ERRCODE_SUCC) {
        s_transmitting = false;
        return false;
    }

    return true;
}

/**
 * @brief 再次把本模块的 UART 属性写入硬件。
 * @return 属性写入成功时为 true。
 */
bool h21e_fw_uart_apply_attr(void)
{
    return uapi_uart_set_attr(UART_BUS_0, &s_uart_attr) == ERRCODE_SUCC;
}
