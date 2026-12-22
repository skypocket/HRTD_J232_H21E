/**
 * @file wired_pps.c
 * @brief 关联台架捕获与共同秒并在异常时撤销同步
 * @details 不依赖 HAL。首沿只建立秒号锚点，第二条边沿确认整秒周期。
 * @version 0.1.0
 * @date 2026-12-17
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-17 初版。
 */
#include "wired_pps.h"

#include <stddef.h>

/**
 * @brief 保存新布防的基线并清除上次相位。
 * @param[out] pps 非空输出，验证通过后整体替换。
 * @param[in] baseline 非空计数快照，按值复制。
 * @param[in] timing 硬件计数频率与允许偏差。
 * @param[in] time_domain 共同时间域。
 * @param[in] first_second 基线后的第一条上升沿对应秒号。
 * @return OK 已等待首沿；EINVAL 配置不合法且状态未修改。
 */
status_t wired_pps_arm(wired_pps_t *pps, const wired_pps_capture_t *baseline,
                       wired_pps_timing_t timing, uint16_t time_domain,
                       uint32_t first_second)
{
    if (pps == NULL || baseline == NULL || timing.tick_hz == 0U ||
        (uint64_t)timing.tolerance * 2U >= timing.tick_hz) {
        return EINVAL;
    }

    *pps = (wired_pps_t){
        .last = *baseline, .tick_hz = timing.tick_hz, .tolerance = timing.tolerance,
        .second = first_second, .time_domain = time_domain, .armed = true
    };
    return OK;
}

/**
 * @brief 清除秒号锚点，通知已经安装过有效纪元的调用方撤销窗口。
 * @param[in,out] pps 非空同步状态。
 * @param[out] epoch 非空输出，先前未锁定时保持原值。
 * @return OK 输出失锁观测；EAGAIN 此前也未锁定。
 */
static status_t lose_sync(wired_pps_t *pps, timing_epoch_t *epoch)
{
    bool was_valid = pps->valid;
    pps->valid = false;
    pps->armed = false;
    if (was_valid) {
        *epoch = (timing_epoch_t){ .time_domain = pps->time_domain };
    }
    return was_valid ? OK : EAGAIN;
}

/**
 * @brief 用同源硬件计数转换为微秒，先整秒后余数以避免直接乘法溢出。
 * @param[in] tick 扩展硬件计数。
 * @param[in] tick_hz 非零计数频率，Hz。
 * @return 自定时器启动起的微秒数。
 */
static uint64_t tick_to_us(uint64_t tick, uint32_t tick_hz)
{
    return tick / tick_hz * 1000000U + tick % tick_hz * 1000000U / tick_hz;
}

/**
 * @brief 发布已通过周期检查的下一秒，或在丢沿时发布一次失锁。
 * @param[in,out] pps 已零初始化或布防的非空状态。
 * @param[in] capture 非空快照，计数和边沿须来自同一次读取。
 * @param[out] epoch 非空输出，EAGAIN 和 EINVAL 时保持不变。
 * @return OK 产生纪元事件；EAGAIN 等待边沿或重新布防；EINVAL 参数为空。
 */
status_t wired_pps_take_epoch(wired_pps_t *pps, const wired_pps_capture_t *capture,
                              timing_epoch_t *epoch)
{
    if (pps == NULL || capture == NULL || epoch == NULL) {
        return EINVAL;
    }
    if (!pps->armed) {
        return EAGAIN;
    }

    uint32_t edges = capture->count - pps->last.count;
    uint64_t period_max = (uint64_t)pps->tick_hz + pps->tolerance;
    if (capture->overruns != pps->last.overruns || edges > 1U ||
        capture->now_tick < capture->capture_tick) {
        return lose_sync(pps, epoch);
    }
    if (edges == 0U) {
        if (pps->first_seen && capture->now_tick - pps->last.capture_tick > period_max) {
            return lose_sync(pps, epoch);
        }
        return EAGAIN;
    }
    if (!pps->first_seen) {
        pps->first_seen = true;
        pps->last = *capture;
        return EAGAIN;
    }

    uint64_t period = capture->capture_tick - pps->last.capture_tick;
    if (period < pps->tick_hz - pps->tolerance || period > period_max ||
        capture->now_tick - capture->capture_tick > period_max || pps->second == UINT32_MAX) {
        return lose_sync(pps, epoch);
    }
    pps->last = *capture;
    ++pps->second;
    pps->valid = true;
    *epoch = (timing_epoch_t){
        .time_domain = pps->time_domain, .second = pps->second,
        .pps_tick = capture->capture_tick,
        .pps_mono_us = tick_to_us(capture->capture_tick, pps->tick_hz),
        .tick_hz = pps->tick_hz, .phase_valid = true, .second_valid = true, .quality = 1U
    };
    return OK;
}
