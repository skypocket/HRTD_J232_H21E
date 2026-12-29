/**
 * @file hrtd_j232_timing.h
 * @brief H21E 固件使用的 PPS 观测类型
 * @details 与 F407 设备侧 timing_epoch_t 的字段保持一一对应；模组工程不引入
 *          MCU 设备目录。时间域、秒号和本地捕获值共同描述一次 PPS 边沿。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#ifndef HRTD_J232_TIMING_H
#define HRTD_J232_TIMING_H

#include <stdbool.h>
#include <stdint.h>

/** @brief 一次 PPS 边沿观测，供 H21E 固件按共同秒排程。 */
typedef struct {
    uint16_t time_domain; /**< 共同时间域。 */
    uint32_t second;      /**< PPS 边沿对应的共同秒。 */
    uint64_t pps_tick;    /**< 硬件捕获值，缺失时为零。 */
    uint64_t pps_mono_us; /**< 同一边沿在业务调度时钟中的本地微秒坐标。 */
    uint32_t tick_hz;     /**< 捕获计数频率，未知为零。 */
    bool phase_valid;     /**< PPS 相位有效。 */
    bool second_valid;    /**< 秒号已经配对。 */
    uint8_t quality;      /**< 授时质量位。 */
} timing_epoch_t;

#endif
