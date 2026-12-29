/** @file tcxo.h @brief 仅供主机回放使用的 SDK 替身，不连接硬件。 */
#pragma once
#define uapi_tcxo_get_us() UINT64_C(1000000)
