/** @file pm_pmu.h @brief 仅供主机回放使用的 SDK 替身，不连接硬件。 */
#pragma once
#define ERRCODE_SUCC                  0
#define uapi_pmu_control(action, pin) ERRCODE_SUCC
