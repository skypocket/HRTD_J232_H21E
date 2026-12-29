/**
 * @file test_hd21e_pps.c
 * @brief H21E Client 有线 PPS 状态机主机测试
 * @details 验证一秒预约、脉宽传递、首边沿秒号、每秒计数、停止和失败回退。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "hd21e_pps.h"

#include <assert.h>

static uint64_t s_now;      /**< 测试时间。 */
static unsigned s_starts;   /**< 平台启动次数。 */
static unsigned s_stops;    /**< 平台停止次数。 */
static uint16_t s_width_us; /**< 最近启动的脉宽。 */
static bool s_start_ok;     /**< 平台启动结果。 */

/**
 * @brief 平台启动替身。
 * @param[in] ctx 测试回调不使用上下文，可为空。
 * @param[in] width_us 记录请求的脉宽，单位为微秒。
 * @return s_start_ok。
 */
static bool fake_start(void *ctx, uint16_t width_us)
{
    (void)ctx;
    ++s_starts;
    s_width_us = width_us;
    return s_start_ok;
}

/**
 * @brief 平台停止替身。
 * @param[in] ctx 测试回调不使用上下文，可为空。
 */
static void fake_stop(void *ctx)
{
    (void)ctx;
    ++s_stops;
}

/**
 * @brief 平台取时替身。
 * @param[in] ctx 测试回调不使用上下文，可为空。
 * @return s_now。
 */
static uint64_t fake_now(void *ctx)
{
    (void)ctx;
    return s_now;
}

/** @brief 执行 PPS 状态机测试。 @return 全部通过时为零。 */
int main(void)
{
    const hd21e_pps_ops_t ops = {
        .ctx = NULL, .start = fake_start, .stop = fake_stop, .now = fake_now};
    hd21e_pps_t pps           = {0};
    hd21e_pps_status_t status = {0};

    assert(hd21e_pps_init(&pps, &ops) == OK);
    hd21e_pps_get_status(&pps, &status);
    assert(status.state == HD21E_PPS_STOPPED);

    s_start_ok = true;
    s_now      = 0U;
    assert(hd21e_pps_start(&pps, 2U, 10U, 10000U) == OK);
    assert(hd21e_pps_start(&pps, 2U, 10U, 10000U) == EBUSY);
    assert(hd21e_pps_start(&pps, 2U, 10U, 0U) == EINVAL);

    assert(hd21e_pps_step(&pps, 999999U) == OK);
    assert(s_starts == 0U);
    assert(hd21e_pps_step(&pps, 1000000U) == OK);
    assert(s_starts == 1U && s_width_us == 10000U);
    hd21e_pps_get_status(&pps, &status);
    assert(status.state == HD21E_PPS_RUNNING && status.pulse_count == 1U &&
           status.last_second == 10U && status.time_domain == 2U);

    assert(hd21e_pps_step(&pps, 1999999U) == OK);
    hd21e_pps_get_status(&pps, &status);
    assert(status.pulse_count == 1U && status.last_second == 10U);
    assert(hd21e_pps_step(&pps, 2000000U) == OK);
    hd21e_pps_get_status(&pps, &status);
    assert(status.pulse_count == 2U && status.last_second == 11U);
    assert(hd21e_pps_step(&pps, 2500000U) == OK);
    hd21e_pps_get_status(&pps, &status);
    assert(status.pulse_count == 2U && status.last_second == 11U);

    assert(hd21e_pps_stop(&pps) == OK);
    assert(s_stops == 1U);
    hd21e_pps_get_status(&pps, &status);
    assert(status.state == HD21E_PPS_STOPPED && status.pulse_count == 2U);
    assert(hd21e_pps_stop(&pps) == OK);
    assert(s_stops == 1U);

    s_start_ok = false;
    s_now      = 100U;
    assert(hd21e_pps_start(&pps, 2U, 20U, 10000U) == OK);
    assert(hd21e_pps_step(&pps, 1100000U) == EIO);
    hd21e_pps_get_status(&pps, &status);
    assert(status.state == HD21E_PPS_STOPPED);
    return 0;
}
