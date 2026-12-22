/**
 * @file time_types.h
 * @brief 跨模块使用的共同时刻与 PPS 观测结构
 * @details 时间域和秒号由授时模块与板级配置确定。PPS 边沿的本地捕获值和业务调度
 *          时钟坐标分开保存，允许两者分辨率不同而仍能建立同一采样/业务时轴。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版，按软件设计方案附录 A.5 定义。
 */
#ifndef HRTD_J232_TIME_TYPES_H
#define HRTD_J232_TIME_TYPES_H

#include <stdbool.h>
#include <stdint.h>

/**
 * @brief 共同时刻。
 * @details second 为共同秒号，ns 为秒内纳秒且必须小于 1,000,000,000。
 *          quality 由授时状态和本地捕获有效性决定，零表示未验证。
 */
typedef struct {
    uint16_t time_domain; /**< 共同时间域，跨节点必须一致。 */
    uint32_t second;      /**< 共同秒号。 */
    uint32_t ns;          /**< 秒内纳秒。 */
    uint8_t quality;      /**< 时间质量位，含义由 time 模块定义。 */
} stamp_t;

/**
 * @brief 一次 PPS 边沿观测。
 * @details pps_tick 是硬件捕获值，pps_mono_us 是同一 PPS 边沿在业务调度时钟中的
 *          坐标。phase_valid 表示边沿本身可信，second_valid 表示秒号与边沿已关联。
 */
typedef struct {
    uint16_t time_domain; /**< 共同时间域。 */
    uint32_t second;      /**< 该 PPS 边沿对应的共同秒号。 */
    uint64_t pps_tick;    /**< 硬件捕获的本地计数。 */
    uint64_t pps_mono_us; /**< 边沿在调度时钟中的本地微秒坐标。 */
    uint32_t tick_hz;     /**< pps_tick 的计数频率。 */
    bool phase_valid;     /**< PPS 边沿周期和信号质量有效。 */
    bool second_valid;    /**< second 已经过授时模块或共同秒源确认。 */
    uint8_t quality;      /**< 综合质量位。 */
} timing_epoch_t;

#endif
