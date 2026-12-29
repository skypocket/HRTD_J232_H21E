/**
 * @file hd21e_pps.h
 * @brief H21E Client 有线 PPS 输出状态机
 * @details 通过平台回调启停 1 Hz 脉冲输出。启动时延后一秒开始，第一条上升沿对应
 *          first_second，此后每秒递增；状态查询给出状态、时间域、最近秒号和累计脉冲。
 *          平台实现负责把 start/stop 落到 GPIO 和定时器，并保证停止时引脚为低。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版，按 H21E 分册第 7 节 PPS 启停/状态语义建立。
 */
#ifndef HD21E_PPS_H
#define HD21E_PPS_H

#include "hrtd_j232_status.h"

#include <stdbool.h>
#include <stdint.h>

/** @brief PPS 输出状态。 */
typedef enum {
    HD21E_PPS_STOPPED = 0, /**< 输出停止且引脚为低。 */
    HD21E_PPS_ARMED   = 1, /**< 等待一秒延迟到期。 */
    HD21E_PPS_RUNNING = 2  /**< 已启动 1 Hz 输出。 */
} hd21e_pps_state_t;

/** @brief 平台脉冲输出回调。 */
typedef struct {
    void *ctx;                                   /**< 原样传给回调的上下文。 */
    bool (*start)(void *ctx, uint16_t width_us); /**< 启动 1 Hz、脉宽 width_us 的输出。 */
    void (*stop)(void *ctx);                     /**< 停止输出并把引脚置低。 */
    uint64_t (*now)(void *ctx);                  /**< 读取单调微秒，启动函数使用。 */
} hd21e_pps_ops_t;

/** @brief PPS 输出实例。 */
typedef struct {
    hd21e_pps_ops_t ops;   /**< 平台回调。 */
    uint8_t state;         /**< hd21e_pps_state_t 值。 */
    uint16_t time_domain;  /**< 当前时间域。 */
    uint32_t first_second; /**< 第一条上升沿对应的秒号。 */
    uint32_t last_second;  /**< 最近已发送脉冲对应的秒号。 */
    uint32_t pulse_count;  /**< 本次启动已发出的脉冲数。 */
    uint16_t width_us;     /**< 输出脉宽。 */
    uint64_t arm_us;       /**< 启动后第一条上升沿的本地微秒时刻。 */
} hd21e_pps_t;

/** @brief PPS 状态快照。 */
typedef struct {
    uint8_t state;        /**< hd21e_pps_state_t 值。 */
    uint16_t time_domain; /**< 时间域。 */
    uint32_t last_second; /**< 最近已发秒号。 */
    uint32_t pulse_count; /**< 累计脉冲数。 */
} hd21e_pps_status_t;

/**
 * @brief 初始化 PPS 状态机。
 * @param[out] pps 实例。
 * @param[in] ops 平台回调，启动、停止和取时均必须提供。
 * @retval OK 已初始化并保持停止。
 * @retval EINVAL 参数或回调不完整。
 * @note 不主动操作引脚；由调用方保证引脚初始为低。
 */
status_t hd21e_pps_init(hd21e_pps_t *pps, const hd21e_pps_ops_t *ops);

/**
 * @brief 预约一秒后开始输出。
 * @param[in,out] pps 实例。
 * @param[in] time_domain 共同时间域。
 * @param[in] first_second 第一条上升沿对应的秒号。
 * @param[in] width_us 脉宽，必须大于零。
 * @retval OK 已进入 ARMED，等待 step 启动输出。
 * @retval EBUSY 已在预约或运行。
 * @retval EINVAL 参数或状态非法。
 * @note 首次上升沿时刻由启动调用时的 ops->now() 加一秒确定，调用方需周期性 step。
 */
status_t hd21e_pps_start(hd21e_pps_t *pps, uint16_t time_domain, uint32_t first_second,
                         uint16_t width_us);

/**
 * @brief 停止输出并把状态机置为停止。
 * @param[in,out] pps 实例。
 * @retval OK 已停止；原本停止时也返回 OK。
 * @retval EINVAL 参数非法。
 * @note 运行中会调用平台 stop；预约中直接取消，不产生脉冲。
 */
status_t hd21e_pps_stop(hd21e_pps_t *pps);

/**
 * @brief 推进 PPS 状态机。
 * @param[in,out] pps 实例。
 * @param[in] now_us 当前本地微秒，必须单调。
 * @retval OK 已推进或尚未到期。
 * @retval EINVAL 参数非法。
 * @retval EIO 平台启动失败，状态机已回到停止。
 * @retval ETIME 秒号或脉冲数将溢出，已停止输出。
 * @note 状态计数从输出启动时刻按整数秒推算。实际输出的相位和边沿数量须上板测量。
 */
status_t hd21e_pps_step(hd21e_pps_t *pps, uint64_t now_us);

/**
 * @brief 读取状态快照。
 * @param[in] pps 实例。
 * @param[out] out 状态输出。
 * @note 参数为空时不做任何事；状态不会因查询而改变。
 */
void hd21e_pps_get_status(const hd21e_pps_t *pps, hd21e_pps_status_t *out);

#endif
