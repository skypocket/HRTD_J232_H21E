/**
 * @file status_led.c
 * @brief 单灯灯型选择与毫秒节拍计算
 * @details 通过主循环观察提交帧数的变化，区分采样启动、停滞与其他台架状态。
 * @version 0.1.0
 * @date 2026-12-17
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-17 初版。
 */
#include "status_led.h"

enum {
    START_TIMEOUT_MS  = 2000U,
    SAMPLE_TIMEOUT_MS = 500U,
    PATTERN_MS        = 1600U,
    PULSE_SPACING_MS  = 240U,
    PULSE_ON_MS       = 100U,
    FAST_HALF_MS      = 125U,
    BOOT_ON_MS        = 500U
};

/**
 * @brief 记录应用启动节拍，允许 ADC 等待 PPS 或回退到本地时钟。
 * @param[out] led 非空对象，旧的灯型和样本统计将被清除。
 * @param[in] now_ms 当前 HAL 毫秒节拍。
 */
void status_led_init(status_led_t *led, uint32_t now_ms)
{
    *led = (status_led_t){
        .progress_ms = now_ms,
        .mode_ms     = now_ms,
        .mode        = STATUS_LED_STARTING};
}

/**
 * @brief 优先报告采样停滞，其次报告无线或授时尚未就绪。
 * @param[in] led 非空状态，已记录当前输入所体现的采样进展。
 * @param[in] input 非空的模组链路与 PPS 状态快照。
 * @param[in] now_ms 当前毫秒节拍。
 * @return 当前应显示的状态，启动宽限期从状态初始化时起算。
 */
static status_led_mode_t select_mode(const status_led_t *led, const status_led_input_t *input,
                                     uint32_t now_ms)
{
    uint32_t idle_ms = now_ms - led->progress_ms;
    if (!led->sampled) {
        return idle_ms < START_TIMEOUT_MS ? STATUS_LED_STARTING : STATUS_LED_SAMPLE_LOST;
    }
    if (idle_ms >= SAMPLE_TIMEOUT_MS) {
        return STATUS_LED_SAMPLE_LOST;
    }
    if (!input->radio_link) {
        return STATUS_LED_RADIO_DOWN;
    }
    return input->pps_locked ? STATUS_LED_NORMAL : STATUS_LED_PPS_WAIT;
}

/**
 * @brief 将已选灯型转换为当前 GPIO 电平的逻辑值。
 * @param[in] mode 当前显示状态。
 * @param[in] elapsed_ms 自状态转换以来的毫秒数。
 * @return 应点亮时为 true，正常与等待灯型使用同一周期便于按闪烁次数识别。
 */
static bool pattern_on(status_led_mode_t mode, uint32_t elapsed_ms)
{
    unsigned int pulses = 1U;
    switch (mode) {
        case STATUS_LED_STARTING:
            return elapsed_ms % 1000U < BOOT_ON_MS;
        case STATUS_LED_SAMPLE_LOST:
            return elapsed_ms / FAST_HALF_MS % 2U == 0U;
        case STATUS_LED_RADIO_DOWN:
            pulses = 2U;
            break;
        case STATUS_LED_PPS_WAIT:
            pulses = 3U;
            break;
        case STATUS_LED_NORMAL:
            break;
    }
    uint32_t offset_ms = elapsed_ms % PATTERN_MS;
    return offset_ms < pulses * PULSE_SPACING_MS && offset_ms % PULSE_SPACING_MS < PULSE_ON_MS;
}

/**
 * @brief 刷新最近的采样进展，从新状态的第一闪开始显示。
 * @param[in,out] led 非空运行状态，由同一主循环调用。
 * @param[in] input 非空快照，帧数为零只表示该纪元尚未提交数据。
 * @param[in] now_ms 本地毫秒节拍，时间差按无符号计算。
 * @return 应点亮时为 true；函数耗时与调用间隔无关。
 */
bool status_led_step(status_led_t *led, const status_led_input_t *input, uint32_t now_ms)
{
    if (input->frames != 0U && (input->epoch != led->epoch || input->frames != led->frames)) {
        led->progress_ms = now_ms;
        led->sampled     = true;
    }
    led->epoch  = input->epoch;
    led->frames = input->frames;

    status_led_mode_t mode = select_mode(led, input, now_ms);
    if (mode != led->mode) {
        led->mode    = mode;
        led->mode_ms = now_ms;
    }
    return pattern_on(led->mode, now_ms - led->mode_ms);
}
