/**
 * @file client_pps_board.c
 * @brief 测试底板 Client 软件 PPS 输出
 * @details PPS 由 GPIO23（J3.3）软件输出，周期 1 s、脉宽由状态机配置；
 *          D5 状态灯独立使用 GPIO31。GPIO 空闲时保持低电平。
 * @version 0.1.0
 * @date 2026-12-17
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-17 初版，PWM 改为软件输出。
 */
#include "client_pps_board.h"

#include "gpio.h"
#include "pinctrl.h"
#include "tcxo.h"

#include <stddef.h>

enum {
    PPS_PERIOD_US           = 1000000U,
    LED_SCAN_HALF_PERIOD_US = 125000U,
    LED_LINK_HALF_PERIOD_US = 500000U
};

#define CLIENT_PPS_GPIO S_MGPIO23
#define CLIENT_LED_GPIO S_MGPIO31

/** @brief 状态灯模式，用于在模式切换时重置相位。 */
typedef enum {
    CLIENT_LED_UNSET = 0U, /**< 初始化后等待第一次状态更新。 */
    CLIENT_LED_SCAN  = 1U, /**< 无节点在线，快闪。 */
    CLIENT_LED_LINK  = 2U  /**< 至少一个节点在线，慢闪。 */
} client_led_mode_t;

static client_led_mode_t s_led_mode; /**< 当前状态灯模式。 */
static uint64_t s_led_since_us;      /**< 当前模式开始时刻。 */
static bool s_led_on;                /**< 最近一次写入 D5 的电平。 */
static bool s_pps_on;                /**< 最近一次写入 PPS 引脚的电平。 */

/**
 * @brief 将 PPS 引脚初始化为低电平 GPIO。
 * @return SDK 接受全部 GPIO 操作时为 true。
 * @note 角色任务调用，GPIO 电平寄存器在切换引脚复用前写入。
 */
static bool drive_low(void)
{
    return uapi_gpio_set_val(CLIENT_PPS_GPIO, GPIO_LEVEL_LOW) == ERRCODE_SUCC &&
           uapi_gpio_set_dir(CLIENT_PPS_GPIO, GPIO_DIRECTION_OUTPUT) == ERRCODE_SUCC &&
           uapi_pin_set_mode(CLIENT_PPS_GPIO, HAL_PIO_FUNC_GPIO) == ERRCODE_SUCC;
}

/**
 * @brief 将独立的 D5 状态灯引脚初始化为低电平 GPIO。
 * @return SDK 接受全部 GPIO 操作时为 true。
 */
static bool led_low(void)
{
    return uapi_gpio_set_val(CLIENT_LED_GPIO, GPIO_LEVEL_LOW) == ERRCODE_SUCC &&
           uapi_gpio_set_dir(CLIENT_LED_GPIO, GPIO_DIRECTION_OUTPUT) == ERRCODE_SUCC &&
           uapi_pin_set_mode(CLIENT_LED_GPIO, HAL_PIO_FUNC_GPIO) == ERRCODE_SUCC;
}

/**
 * @brief 设置 PPS 输出电平并记录最近状态。
 * @param[in] high true 输出高电平，false 输出低电平。
 * @return SDK 接受 GPIO 写入时为 true。
 */
static bool set_pps_level(bool high)
{
    if (uapi_gpio_set_val(CLIENT_PPS_GPIO, high ? GPIO_LEVEL_HIGH : GPIO_LEVEL_LOW) !=
        ERRCODE_SUCC) {
        return false;
    }

    s_pps_on = high;
    return true;
}

/**
 * @brief 软件 PPS 启动回调，保持引脚低电平并由主循环产生脉冲。
 * @param[in] context 未使用。
 * @param[in] width_us 高电平宽度，由状态机保存。
 * @return 始终返回 true。
 */
static bool start_software(void *context, uint16_t width_us)
{
    (void)context;
    (void)width_us;
    return set_pps_level(false);
}

/**
 * @brief 软件 PPS 停止回调，将输出置低。
 * @param[in] context 未使用。
 */
static void stop_software(void *context)
{
    (void)context;
    (void)set_pps_level(false);
}

/**
 * @brief 读取与 Client 调度同源的扩展单调微秒。
 * @param[in] context 未使用，可为空。
 * @return TCXO 单调微秒数。
 */
static uint64_t read_now(void *context)
{
    (void)context;
    return uapi_tcxo_get_us();
}

/**
 * @brief 在 SDK 任务启动期初始化 GPIO23 软件 PPS 和独立的 D5 状态灯。
 * @param[out] pps 非空状态，失败时不修改。
 * @return OK 初始电平为低；EINVAL 输出为空；EIO SDK 初始化失败。
 */
status_t client_pps_board_init(hd21e_pps_t *pps)
{
    if (pps == NULL) {
        return EINVAL;
    }
    uapi_gpio_init();
    if (!drive_low() || !led_low()) {
        return EIO;
    }
    s_led_mode                = CLIENT_LED_UNSET;
    s_led_on                  = false;
    const hd21e_pps_ops_t ops = {
        .start = start_software, .stop = stop_software, .now = read_now};
    return hd21e_pps_init(pps, &ops);
}

/**
 * @brief 按 TCXO 时间驱动软件 PPS 输出。
 * @param[in] pps 非空 PPS 状态机。
 * @param[in] now_us 当前 TCXO 单调微秒。
 * @note 每个轮询周期调用；1 s 周期内输出 width_us 高电平。
 *       非 RUNNING 状态保持低电平，不访问 PWM。
 */
void client_pps_board_pps_update(const hd21e_pps_t *pps, uint64_t now_us)
{
    bool high = false;

    if (pps != NULL && pps->state == (uint8_t)HD21E_PPS_RUNNING &&
        pps->width_us != 0U && now_us >= pps->arm_us) {
        high = ((now_us - pps->arm_us) % PPS_PERIOD_US) < pps->width_us;
    }

    if (high != s_pps_on) {
        (void)set_pps_level(high);
    }
}

/**
 * @brief 用底板红色 LED 指示链路状态。
 * @param[in] link_online 是否至少一个节点在线。
 * @param[in] now_us 当前单调微秒。
 * @note D5 使用独立 GPIO31，与 GPIO23 上的 PPS 输出分离。
 *       无连接时亮灭各 125 ms，连接后亮灭各 500 ms。切换模式从亮相重新计时。
 */
void client_pps_board_led_update(bool link_online, uint64_t now_us)
{
    client_led_mode_t mode = link_online ? CLIENT_LED_LINK : CLIENT_LED_SCAN;

    if (mode != s_led_mode) {
        s_led_mode     = mode;
        s_led_since_us = now_us;
    }

    uint32_t half_period_us = link_online ? LED_LINK_HALF_PERIOD_US : LED_SCAN_HALF_PERIOD_US;
    bool desired            = ((now_us - s_led_since_us) % (2U * half_period_us)) < half_period_us;

    if (desired != s_led_on &&
        uapi_gpio_set_val(CLIENT_LED_GPIO, desired ? GPIO_LEVEL_HIGH : GPIO_LEVEL_LOW) == ERRCODE_SUCC) {
        s_led_on = desired;
    }
}
