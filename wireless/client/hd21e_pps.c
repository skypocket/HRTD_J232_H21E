/**
 * @file hd21e_pps.c
 * @brief H21E Client 有线 PPS 输出状态机实现
 * @details 一秒预约、平台启停和按整数秒更新状态；不直接访问 GPIO 或定时器寄存器。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "hd21e_pps.h"

#include <string.h>

/** @brief 首条脉冲相对启动调用的延迟。 */
enum {
    PPS_START_DELAY_US = 1000000U,
    PPS_PERIOD_US      = 1000000U
};

/**
 * @brief 初始化 PPS 状态机。
 * @param[out] pps 实例。
 * @param[in] ops 平台回调。
 * @return OK 或 EINVAL。
 */
status_t hd21e_pps_init(hd21e_pps_t *pps, const hd21e_pps_ops_t *ops)
{
    if (pps == NULL || ops == NULL || ops->start == NULL ||
        ops->stop == NULL || ops->now == NULL) {
        return EINVAL;
    }

    memset(pps, 0, sizeof(*pps));
    pps->ops   = *ops;
    pps->state = (uint8_t)HD21E_PPS_STOPPED;
    return OK;
}

/**
 * @brief 预约一秒后启动输出。
 * @param[in,out] pps 实例。
 * @param[in] time_domain 时间域。
 * @param[in] first_second 第一条上升沿的秒号。
 * @param[in] width_us 脉宽。
 * @return OK、EBUSY 或 EINVAL。
 */
status_t hd21e_pps_start(hd21e_pps_t *pps, uint16_t time_domain, uint32_t first_second,
                         uint16_t width_us)
{
    if (pps == NULL || width_us == 0U) {
        return EINVAL;
    }

    if (pps->state != (uint8_t)HD21E_PPS_STOPPED) {
        return EBUSY;
    }

    pps->time_domain  = time_domain;
    pps->first_second = first_second;
    pps->last_second  = first_second;
    pps->pulse_count  = 0U;
    pps->width_us     = width_us;
    pps->arm_us       = pps->ops.now(pps->ops.ctx) + PPS_START_DELAY_US;
    pps->state        = (uint8_t)HD21E_PPS_ARMED;
    return OK;
}

/**
 * @brief 停止输出。
 * @param[in,out] pps 实例。
 * @return OK 或 EINVAL。
 */
status_t hd21e_pps_stop(hd21e_pps_t *pps)
{
    if (pps == NULL) {
        return EINVAL;
    }

    if (pps->state == (uint8_t)HD21E_PPS_RUNNING) {
        pps->ops.stop(pps->ops.ctx);
    }

    pps->state = (uint8_t)HD21E_PPS_STOPPED;
    return OK;
}

/**
 * @brief 到达预约时刻后启动输出，并以实际提交时刻作为首沿的本地估计。
 * @param[in,out] pps 角色任务独占的非空状态，启停来自同一上下文。
 * @param[in] now_us 本轮读取的单调微秒，与平台取时回调同源。
 * @return OK 已推进或尚未到期；EINVAL 参数为空；EIO 启动失败；ETIME 共同秒或计数将溢出。
 */
status_t hd21e_pps_step(hd21e_pps_t *pps, uint64_t now_us)
{
    if (pps == NULL) {
        return EINVAL;
    }

    if (pps->state == (uint8_t)HD21E_PPS_ARMED) {
        if (now_us < pps->arm_us) {
            return OK;
        }

        if (!pps->ops.start(pps->ops.ctx, pps->width_us)) {
            pps->state = (uint8_t)HD21E_PPS_STOPPED;
            return EIO;
        }

        uint64_t started_us = pps->ops.now(pps->ops.ctx);
        pps->arm_us         = started_us > now_us ? started_us : now_us;
        now_us              = pps->arm_us;
        pps->state          = (uint8_t)HD21E_PPS_RUNNING;
        pps->pulse_count    = 1U;
        pps->last_second    = pps->first_second;
    }

    if (pps->state == (uint8_t)HD21E_PPS_RUNNING && now_us >= pps->arm_us) {
        uint64_t seconds = (now_us - pps->arm_us) / PPS_PERIOD_US;

        if (seconds > UINT32_MAX - pps->first_second || seconds >= UINT32_MAX) {
            (void)hd21e_pps_stop(pps);
            return ETIME;
        }
        pps->pulse_count = (uint32_t)(seconds + 1U);
        pps->last_second = pps->first_second + (uint32_t)seconds;
    }

    return OK;
}

/**
 * @brief 读取 PPS 状态快照。
 * @param[in] pps 实例。
 * @param[out] out 输出。
 */
void hd21e_pps_get_status(const hd21e_pps_t *pps, hd21e_pps_status_t *out)
{
    if (pps == NULL || out == NULL) {
        return;
    }

    out->state       = pps->state;
    out->time_domain = pps->time_domain;
    out->last_second = pps->last_second;
    out->pulse_count = pps->pulse_count;
}
