/**
 * @file test_mcu_h21e.c
 * @brief 两款 MCU 共用的 H21E 板级绑定回归
 * @details 通过 GPIO 和 DMA 替身验证真实共享线格式上的唤醒检查、缺口和 BOOT 重置。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "main.h"
#include "hd21e_f407.h"
#include "sampling.h"
#include "uart6_dma.h"

#include <assert.h>
#include <string.h>

static uint8_t s_incoming[H21E_UART_FRAME_MAX]; /**< 模拟 DMA 接收的记录或残片。 */
static size_t s_in_length;                      /**< 当前未读数据长度。 */
static size_t s_in_index;                       /**< 当前批次的消费进度。 */
static bool s_gap;                              /**< 下一次读取要报告一次缺口。 */
static uint64_t s_now_us;                       /**< 单调测试时钟，复位延时也计入。 */
static GPIO_PinState s_reset;                   /**< 低有效的模组复位脚。 */
static GPIO_PinState s_wake;                    /**< MCU WAKE 脚的模拟输出。 */
static GPIO_PinState s_ready;                   /**< 模组 READY 脚的模拟输入。 */
static h21e_record_t s_sent;                    /**< 最后一条真实编码发出的 UART 记录。 */

/** @brief 返回模拟时钟。 @return 自测试启动以来的微秒数。 */
uint64_t sampling_now_us(void)
{
    return s_now_us;
}

/** @brief 按生产驱动的复位时序推进测试时钟。 @param[in] ms 延时毫秒数。 */
void HAL_Delay(uint32_t ms)
{
    s_now_us += (uint64_t)ms * 1000U;
}

/**
 * @brief 记录 WAKE 和复位电平，拒绝测试中出现错误的引脚选择。
 * @param[in] port 引脚所在端口。
 * @param[in] pin 唤醒脚的掩码。
 * @param[in] value 新的输出电平。
 */
void HAL_GPIO_WritePin(uint16_t port, uint16_t pin, GPIO_PinState value)
{
    if (port == H21E_NRST_GPIO_Port && pin == H21E_NRST_Pin) {
        s_reset = value;
        return;
    }
    assert(port == H21E_WAKE_GPIO_Port && pin == H21E_WAKE_Pin);
    s_wake = value;
}

/**
 * @brief 仅模拟 READY 读取，便于验证硬件门控。
 * @param[in] port 模组就绪脚的端口。
 * @param[in] pin 模组就绪脚的掩码。
 * @return 模拟输入电平。
 * @return 电平为高时返回非零值。
 */
GPIO_PinState HAL_GPIO_ReadPin(uint16_t port, uint16_t pin)
{
    assert(port == H21E_READY_GPIO_Port && pin == H21E_READY_Pin);
    return s_ready;
}

/** @brief 模拟生成 USART6 DMA 接口已经可用。 @return 始终成功。 */
bool uart6_dma_start(void)
{
    return true;
}

/**
 * @brief 从测试接收缓存取本轮数据，或优先注入一个缺口。
 * @param[out] bytes 主循环提供的输出区。
 * @param[in] capacity 本轮最大长度。
 * @param[out] length 实际输出长度。
 * @return 模拟 USART6 DMA 驱动的状态。
 */
uart6_rx_result_t uart6_dma_read(uint8_t *bytes, size_t capacity, size_t *length)
{
    if (s_gap) {
        s_gap   = false;
        *length = 0U;
        return UART6_RX_GAP;
    }

    size_t available = s_in_length - s_in_index;

    *length = available < capacity ? available : capacity;
    memcpy(bytes, s_incoming + s_in_index, *length);
    s_in_index += *length;
    return *length == 0U ? UART6_RX_IDLE : UART6_RX_DATA;
}

/**
 * @brief 用真实 UART 接收器解码模拟 DMA 发送的字节。
 * @param[in] bytes MCU 提交的完整编码记录。
 * @param[in] length 最大线上帧长以内的字节数。
 * @return 得到一条完整可解析记录时为 true。
 */
bool uart6_dma_send(const uint8_t *bytes, size_t length)
{
    h21e_uart_rx_t parser = {0};
    bool valid            = false;

    for (size_t i = 0U; i < length; ++i) {
        valid |= h21e_receive_uart(&parser, bytes[i], &s_sent);
    }

    return valid;
}

/**
 * @brief 把一条报告放入模拟 DMA 流并推进应用。
 * @param[in] report 要交付的模组报告，使用真实 UART 完整性校验。
 */
static void deliver(const h21e_record_t *report)
{
    s_in_index  = 0U;
    s_in_length = h21e_encode_uart(report, s_incoming);
    while (s_in_index < s_in_length) {
        size_t before = s_in_index;
        (void)radio_step(hd21e_f407_device(), s_now_us, 4U);
        assert(s_in_index > before);
    }
}

/**
 * @brief 覆盖实际 READY 门控、递增窗口号、BOOT 重置与串口缺口恢复。
 * @return 全部断言通过时返回 0。
 */
int main(void)
{
    assert(hd21e_f407_bind() == OK);
    radio_dev_t *dev = hd21e_f407_device();
    assert(radio_init(dev) == OK);
    assert(s_reset == GPIO_PIN_SET && s_now_us == 15000U);

    const radio_window_t window = {
        .start_us = s_now_us + 10U, .end_us = s_now_us + 500U, .mask = 1U, .token = 5U, .generation = 1U};
    hd21e_f407_status_t status = {0};
    h21e_record_t boot         = {0};
    h21e_make_boot(&boot);

    s_ready = GPIO_PIN_SET;
    assert(radio_open_rx(dev, &window) == OK);
    (void)radio_step(dev, s_now_us, 4U);
    assert(s_wake == GPIO_PIN_SET && s_sent.type == 0U);
    deliver(&boot);
    assert(s_sent.type == H21E_INSTALL);
    s_sent.type = H21E_INSTALLED;
    deliver(&s_sent);
    s_sent = (h21e_record_t){0};
    hd21e_f407_get_status(&status);
    assert(status.boot_seen && status.boot_count == 1U && !status.window_requested);

    s_ready = GPIO_PIN_RESET;
    assert(radio_open_rx(dev, &window) == OK);
    (void)radio_step(dev, s_now_us, 4U);
    assert(s_sent.type == 0U);
    s_ready = GPIO_PIN_SET;
    (void)radio_step(dev, s_now_us, 4U);
    assert(s_sent.type == H21E_WINDOW_SET && s_sent.token == 1U && s_sent.payload[4] == 1U);
    assert(radio_open_rx(dev, &window) == OK);
    (void)radio_step(dev, s_now_us, 4U);
    assert(s_sent.token == 2U);

    /* 真实驱动应丢弃缺口前的半帧，不得将其与第二次 BOOT 拼接。 */
    s_in_index  = 0U;
    s_in_length = h21e_encode_uart(&boot, s_incoming) / 2U;
    (void)radio_step(dev, s_now_us, 4U);
    hd21e_f407_get_status(&status);
    assert(status.uart_length == s_in_length);
    s_gap = true;
    (void)radio_step(dev, s_now_us, 4U);
    hd21e_f407_get_status(&status);
    assert(status.uart_length == 0U);
    deliver(&boot);
    assert(s_sent.type == H21E_INSTALL);
    s_sent.type = H21E_INSTALLED;
    deliver(&s_sent);
    s_sent = (h21e_record_t){0};
    hd21e_f407_get_status(&status);
    assert(status.boot_count == 2U);
    assert(radio_open_rx(dev, &window) == OK);
    (void)radio_step(dev, s_now_us, 4U);
    assert(s_sent.token == 1U);
    s_now_us = window.end_us;
    (void)radio_step(dev, s_now_us, 4U);
    assert(s_wake == GPIO_PIN_RESET);
    return 0;
}
