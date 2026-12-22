/**
 * @file status_led.h
 * @brief F407 单灯运行状态判定
 * @details 以连续提交的样本、模组链路和 PPS 锁定状态生成灯型。
 * @version 0.1.0
 * @date 2026-12-17
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-17 初版。
 */
#ifndef ACQ_F407_STATUS_LED_H
#define ACQ_F407_STATUS_LED_H

#include <stdbool.h>
#include <stdint.h>

/** @brief 用户灯按优先级显示的台架运行状态。 */
typedef enum {
    STATUS_LED_STARTING,    /**< 启动宽限期内尚未取得首个样本块。 */
    STATUS_LED_SAMPLE_LOST, /**< 首块超时，或近期没有新样本提交。 */
    STATUS_LED_RADIO_DOWN,  /**< 样本持续提交，H21E 尚未报告建链。 */
    STATUS_LED_PPS_WAIT,    /**< 样本和链路有效，PPS 尚未锁定。 */
    STATUS_LED_NORMAL      /**< 样本、H21E 链路和所需的 PPS 均有效。 */
} status_led_mode_t;

/** @brief 一次主循环的状态输入。 */
typedef struct {
    uint32_t epoch;     /**< 采样纪元，重启时变化。 */
    uint32_t frames;    /**< 当前纪元已提交的帧数。 */
    bool radio_link;    /**< H21E 最近报告链路在线。 */
    bool pps_locked;    /**< PPS 共同秒有效；未配置 PPS 的构建置真。 */
} status_led_input_t;

/** @brief 主循环持有的状态灯对象。 */
typedef struct {
    uint32_t epoch;       /**< 最近取样的采样纪元。 */
    uint32_t frames;      /**< 最近取样的已提交帧数。 */
    uint32_t progress_ms; /**< 最近样本进展或开始等待首块的毫秒节拍。 */
    uint32_t mode_ms;     /**< 当前灯型的起始毫秒节拍。 */
    bool sampled;        /**< 启动后至少观察到一次有效进展。 */
    status_led_mode_t mode; /**< 当前显示状态。 */
} status_led_t;

/**
 * @brief 开始等待首块样本并设置启动灯型的时间原点。
 * @param[out] led 非空状态对象，由应用主循环独占。
 * @param[in] now_ms 本地毫秒节拍，允许 32 位自然回绕。
 */
void status_led_init(status_led_t *led, uint32_t now_ms);

/**
 * @brief 根据运行快照刷新灯型并计算当前是否应点亮。
 * @param[in,out] led 非空且已初始化，由应用主循环独占。
 * @param[in] input 非空快照，调用期间借用。
 * @param[in] now_ms 与初始化同源的毫秒节拍，使用无符号差支持回绕。
 * @return 应点亮时为 true；函数不访问 GPIO，也不等待。
 */
bool status_led_step(status_led_t *led, const status_led_input_t *input, uint32_t now_ms);

#endif
