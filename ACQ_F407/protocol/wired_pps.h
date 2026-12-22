/**
 * @file wired_pps.h
 * @brief 采集侧台架 PPS 边沿与共同秒关联
 * @details 消费定时器捕获快照，检测断线、重复处理和丢沿，输出时隙模块需要的纪元。
 * @version 0.1.0
 * @date 2026-12-17
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-17 初版。
 */
#ifndef HRTD_J232_WIRED_PPS_H
#define HRTD_J232_WIRED_PPS_H

#include "device/status.h"
#include "device/time_types.h"

/** @brief 同一次定时器临界区读取的硬件捕获数据。 */
typedef struct {
    uint64_t now_tick;      /**< 当前扩展计数。 */
    uint64_t capture_tick;  /**< 最近一次上升沿的扩展计数。 */
    uint32_t count;         /**< 完成捕获数，允许无符号回绕。 */
    uint32_t overruns;      /**< PPS 捕获覆盖数，允许无符号回绕。 */
} wired_pps_capture_t;

/** @brief 主循环独占的台架 PPS 同步状态，首次调用前零初始化。 */
typedef struct {
    wired_pps_capture_t last; /**< 上次已消费的捕获或布防时的基线。 */
    uint32_t tick_hz;         /**< 硬件计数频率，Hz。 */
    uint32_t tolerance;       /**< 允许的整秒周期误差，单位为计数。 */
    uint32_t second;          /**< 最近边沿秒号，首沿前为预约秒号。 */
    uint16_t time_domain;     /**< 本次布防的共同时间域。 */
    bool armed;               /**< 允许关联边沿。 */
    bool first_seen;          /**< 已消费首沿，下一沿才能验证周期。 */
    bool valid;               /**< 最近连续边沿已建立有效相位和秒号。 */
} wired_pps_t;

/** @brief TIM2 捕获时钟及台架允许的周期偏差。 */
typedef struct {
    uint32_t tick_hz;   /**< 计数频率，Hz。 */
    uint32_t tolerance; /**< 允许的整秒周期误差，必须小于半秒。 */
} wired_pps_timing_t;

/**
 * @brief 以当前捕获计数为基线重新布防，舍弃旧捕获与旧秒号。
 * @param[out] pps 非空状态，主循环独占。
 * @param[in] baseline 非空硬件快照，调用期间借用。
 * @param[in] timing 硬件频率和台架周期容差，按值传入。
 * @param[in] time_domain 共同时间域。
 * @param[in] first_second 第一条新上升沿的预约秒号。
 * @return OK 已布防；EINVAL 参数非法，旧状态保持原值。
 */
status_t wired_pps_arm(wired_pps_t *pps, const wired_pps_capture_t *baseline,
                       wired_pps_timing_t timing, uint16_t time_domain,
                       uint32_t first_second);

/**
 * @brief 领取一条新纪元，或在此前有效时输出一次失锁纪元。
 * @param[in,out] pps 非空布防状态，由主循环串行消费。
 * @param[in] capture 非空捕获快照，须取自布防使用的同一单调计数器。
 * @param[out] epoch 非空输出，只在返回 OK 时写入；本地微秒与 PPS 捕获同源。
 * @return OK 已输出有效或失锁纪元；EAGAIN 无输出；EINVAL 空指针。
 * @note 首沿只锚定秒号。漏沿、捕获覆盖或周期越界后必须重新布防。
 */
status_t wired_pps_take_epoch(wired_pps_t *pps, const wired_pps_capture_t *capture,
                              timing_epoch_t *epoch);

#endif
