/**
 * @file server_install.h
 * @brief 采集侧 HiSpark 固件的安装配置
 * @details 保存采集节点号及绑定的汇集端地址，空地址关闭空口发现。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#ifndef SERVER_INSTALL_H
#define SERVER_INSTALL_H

#include "h21e_bench_addresses.h"

#ifndef HRTD_J232_SERVER_NODE
/** @brief 本机节点地址 1 至 3；量产安装时按板卡配置。 */
#define HRTD_J232_SERVER_NODE 1U
#endif

#if HRTD_J232_SERVER_NODE == 1U
#define HRTD_J232_SERVER_ADDRESS HRTD_J232_NODE_A /**< 本机为节点 A。 */
#elif HRTD_J232_SERVER_NODE == 2U
#define HRTD_J232_SERVER_ADDRESS HRTD_J232_NODE_B /**< 本机为节点 B。 */
#elif HRTD_J232_SERVER_NODE == 3U
#define HRTD_J232_SERVER_ADDRESS HRTD_J232_NODE_C /**< 本机为节点 C。 */
#else
#error HRTD_J232_SERVER_NODE must be 1, 2, or 3
#endif

#ifndef HRTD_J232_AIRTIME_BOUND_US
/** @brief 台架预留的发送时间，单位微秒；需实测校准后用于正式窗口。 */
#define HRTD_J232_AIRTIME_BOUND_US 120000U
#endif

#endif
