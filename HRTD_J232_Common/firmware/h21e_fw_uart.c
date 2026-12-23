/**
 * @file h21e_fw_uart.c
 * @brief H2821E 串口板级接入
 * @details UART0 使用 SDK 板级引脚配置，Server 分批中断接收，Client 用 DMA 接收。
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
 * @brief 把 SDK 接收批次完整复制到事件环，队列溢出时记录缺口并丢弃本批。
 * @param[in] data SDK 接收批次，回调退出后由 SDK 重用。
 * @param[in] length 本批有效字节数。
 */
static void publish_rx(const uint8_t *data, uint32_t length)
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
}

#if !defined(CONFIG_HRTD_J232_ROLE_SERVER)
/** @brief Client 交付本次 DMA 数据并继续接收。 */
static bool enqueue_rx(uint8_t *data, uint32_t length)
{
    publish_rx(data, length);
    return true;
}
#endif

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

#if defined(CONFIG_HRTD_J232_ROLE_SERVER)
/** @brief 每次 FIFO 中断交付已读字节，空闲中断交付尾部。线错误使当前半帧失效。 */
static void server_rx_irq(const void *buffer, uint16_t length, bool error)
{
    if (error) {
        unsigned int saved = osal_irq_lock();
        s_head = 0U;
        s_used = 0U;
        s_gap = true;
        osal_irq_restore(saved);
        h21e_fw_server_notify();
        return;
    }
    if (length != 0U) {
        publish_rx(buffer, length);
    }
}

/** @brief 避免短帧只等 RX DMA 空闲批次，发送仍由 DMA 完成。 */
static bool server_uart_start(void)
{
    static uint8_t rx_fifo[64];
    uart_buffer_config_t buffer = { .rx_buffer = rx_fifo, .rx_buffer_size = sizeof(rx_fifo) };
    const uart_pin_config_t pins = { 0 };
    const uart_extra_attr_t extra = {
        .tx_dma_enable = true,
        .tx_int_threshold = UART_FIFO_INT_TX_LEVEL_EQ_0_CHARACTER,
        .rx_dma_enable = false,
        .rx_int_threshold = UART_FIFO_INT_RX_LEVEL_1_4
    };
    if (uapi_uart_deinit(UART_BUS_0) != ERRCODE_SUCC ||
        uapi_uart_init(UART_BUS_0, &pins, &s_uart_attr, &extra, &buffer) != ERRCODE_SUCC) {
        return false;
    }
    /* 1 表示每次中断读到数据就交付。硬件中断门限仍为 FIFO 的 1/4。 */
    return uapi_uart_register_rx_callback(UART_BUS_0, UART_RX_CONDITION_FULL_OR_SUFFICIENT_DATA_OR_IDLE,
                                           1U, server_rx_irq) == ERRCODE_SUCC;
}
#endif

/**
 * @brief 独占 UART0，按角色配置控制口和接收回调。
 * @return 引脚复用、串口初始化和波特率设置均成功时为 true。
 * @note Client 使用的 uapi_uart_dma_recv_raw_data() 内部固定按 1 Mbit/s 做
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

#if defined(CONFIG_HRTD_J232_ROLE_SERVER)
    if (!server_uart_start()) {
#else
    if (uapi_uart_dma_recv_raw_data(UART_BUS_0, enqueue_rx) != ERRCODE_SUCC) {
#endif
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
