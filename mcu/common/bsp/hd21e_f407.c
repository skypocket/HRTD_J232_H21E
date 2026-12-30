/**
 * @file hd21e_f407.c
 * @brief 采集端板级 HD-21E 设备回调实现
 * @details 用两款板共用的 UART DMA 接口适配 hd21e_io_t。
 *          无线窗口与 PPS 捕获共用采样时基，避免不同计数器之间的偏移和漂移。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "hd21e_f407.h"

#include "hd21e.h"
#include "j232_identity.h"
#ifdef HC32F460
#include "settings.h"
#endif
#include "main.h"
#include "sampling.h"
#include "uart6_dma.h"

static radio_dev_t s_device;    /**< 板级唯一 H21E 设备对象。 */
static hd21e_data_t s_data;     /**< 驱动运行数据。 */
static hd21e_config_t s_config; /**< 回调与节点配置。 */
static bool s_bound;            /**< 是否已完成一次绑定。 */

/**
 * @brief 发送一帧已编码的 H21E UART 记录。
 * @param[in] context 未使用。
 * @param[in] frame 编码帧。
 * @param[in] length 字节数。
 * @return 业务串口 DMA 受理时为 true。
 */
static bool f407_send(void *context, const uint8_t *frame, size_t length)
{
    (void)context;
    return uart6_dma_send(frame, length);
}

/**
 * @brief 从 业务串口 环形 DMA 读取字节。
 * @param[in] context 未使用。
 * @param[out] bytes 目标。
 * @param[in] capacity 容量。
 * @param[out] gap 是否检测到 DMA 覆盖或线错误。
 * @return 读取字节数。
 */
static size_t f407_read(void *context, uint8_t *bytes, size_t capacity, bool *gap)
{
    (void)context;
    size_t length            = 0U;
    uart6_rx_result_t result = uart6_dma_read(bytes, capacity, &length);

    *gap = result == UART6_RX_GAP;
    return result == UART6_RX_DATA ? length : 0U;
}

/**
 * @brief 驱动 WAKE 引脚。
 * @param[in] context 未使用。
 * @param[in] asserted 是否请求模组唤醒。
 */
static void f407_wake(void *context, bool asserted)
{
    (void)context;
    HAL_GPIO_WritePin(H21E_WAKE_GPIO_Port, H21E_WAKE_Pin,
                      asserted ? GPIO_PIN_SET : GPIO_PIN_RESET);
}

/**
 * @brief 读取 READY 引脚。
 * @param[in] context 未使用。
 * @return READY 为高时 true。
 */
static bool f407_ready(void *context)
{
    (void)context;
    return HAL_GPIO_ReadPin(H21E_READY_GPIO_Port, H21E_READY_Pin) == GPIO_PIN_SET;
}

/**
 * @brief 驱动低有效 MOD_NRST 引脚。
 * @param[in] context 未使用。
 * @param[in] asserted 是否拉低复位。
 */
static void f407_reset(void *context, bool asserted)
{
    (void)context;
    HAL_GPIO_WritePin(H21E_NRST_GPIO_Port, H21E_NRST_Pin,
                      asserted ? GPIO_PIN_RESET : GPIO_PIN_SET);
}

/**
 * @brief 读取和 PPS 捕获同源的本地调度时钟。
 * @param[in] context 未使用。
 * @return TIM2 扩展计数换算的微秒。
 * @note 仅在采样层启动 TIM2 后由主循环调用。
 */
static uint64_t f407_now_us(void *context)
{
    (void)context;
    return sampling_now_us();
}

/**
 * @brief 初始化期间按毫秒向上取整延时。
 * @param[in] context 未使用。
 * @param[in] us 微秒数。
 */
static void f407_delay_us(void *context, uint32_t us)
{
    (void)context;
    const uint32_t ms = us / 1000U + (us % 1000U != 0U ? 1U : 0U);

    if (ms != 0U) {
        HAL_Delay(ms);
    }
}

/**
 * @brief 绑定板级回调并启动 业务串口 接收。
 * @return OK、EIO 或 EINVAL。
 */
status_t hd21e_f407_bind(void)
{
    if (s_bound) {
        return OK;
    }

    if (!uart6_dma_start()) {
        return EIO;
    }

    s_config = (hd21e_config_t){
#ifdef HC32F460
        .identity = acq_identity(),
#if ACQ_IDLE_WFI && ACQ_SYSCLK_MHZ == 32
        .scan_lead_us = 15000U,
        .scan_drain_us = 4000U,
#endif
#else
        .identity = J232_FACTORY_ID,
#endif
        .session = 0x1234U,
        .io      = {
            .ctx      = NULL,
            .send     = f407_send,
            .read     = f407_read,
            .wake     = f407_wake,
            .ready    = f407_ready,
            .reset    = f407_reset,
            .now_us   = f407_now_us,
            .delay_us = f407_delay_us}};

    if (hd21e_bind(&s_device, &s_config, &s_data) != OK) {
        return EINVAL;
    }

    s_bound = true;
    return OK;
}

/**
 * @brief 返回静态设备对象。
 * @return 设备指针。
 */
radio_dev_t *hd21e_f407_device(void)
{
    return &s_device;
}

/**
 * @brief 读取驱动所持有的最近一次链路通知。
 * @return 模组绑定完成且最近一次通知为建链时返回 true。
 * @note 主循环串行调用，状态由驱动解码链路通知或 BOOT 记录时更新。
 */
bool hd21e_f407_link_up(void)
{
    return s_bound && s_data.link_up;
}

/**
 * @brief 读取 主控侧 H21E 驱动和窗口/发送状态快照。
 * @param[out] out 非空输出；未绑定时全零。
 */
void hd21e_f407_get_status(hd21e_f407_status_t *out)
{
    if (out == NULL) {
        return;
    }
    if (!s_bound) {
        *out = (hd21e_f407_status_t){0};
        return;
    }

    *out = (hd21e_f407_status_t){
        .boot_seen        = s_data.boot_seen,
        .link_up          = s_data.link_up,
        .wake_high        = s_data.wake_high,
        .window_requested = s_data.window_requested,
        .window_sent      = s_data.window_sent,
        .window_accepted  = s_data.window_accepted,
        .window_active    = s_data.window_active,
        .tx_pending       = s_data.tx_pending,
        .tx_sent          = s_data.tx_sent,
        .phy_valid        = s_data.phy_valid,
        .boot_count       = s_data.boot_count,
        .link_up_count    = s_data.link_up_count,
        .wake_count       = s_data.wake_count,
        .window_id        = s_data.window_id,
        .window_token     = s_data.window_token,
        .window_start_us  = s_data.window_start_us,
        .window_end_us    = s_data.window_end_us,
        .window_flags     = s_data.window_flags,
        .window_ready     = s_data.window_ready,
        .generation       = s_data.generation,
        .tx_token         = s_data.tx_token,
        .tx_source        = s_data.tx_source,
        .tx_destination   = s_data.tx_destination,
        .tx_session       = s_data.tx_session,
        .tx_message_id    = s_data.tx_message_id,
        .tx_length        = s_data.tx_length,
        .tx_retries       = s_data.diag.send_retries,
        .tx_no_result     = s_data.tx_no_result,
        .tx_not_sent      = s_data.tx_not_sent,
        .tx_rejected      = s_data.tx_rejected,
        .tx_partial       = s_data.tx_partial,
        .tx_errors        = s_data.tx_errors,
        .rx_overruns      = s_data.rx_overruns,
        .protocol_errors  = s_data.protocol_errors,
        .uart_length      = (uint32_t)s_data.uart.length,
        .event_count      = s_data.event_count,
        .srv_radio_seen   = s_data.srv_radio_seen,
        .srv_radio        = s_data.srv_radio};
}

bool hd21e_f407_scan_draining(uint64_t now_us)
{
    return s_bound && s_config.scan_drain_us && s_data.window_requested && (s_data.window_flags & HD21E_READY_SCAN) &&
           now_us < s_data.window_end_us && s_data.window_end_us - now_us <= 5000U;
}

hd21e_diag_t hd21e_f407_diag(void)
{
    return s_data.diag;
}
