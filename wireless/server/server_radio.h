/**
 * @file server_radio.h
 * @brief HiSpark Server 的 SLE 服务和扫描执行层
 * @details 板级角色任务调用此模块，将空口事件与 UART 窗口关联。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#ifndef SERVER_RADIO_H
#define SERVER_RADIO_H

#include "server.h"

/** @brief 安装服务、连接和扫描回调后启用 SLE。 @return SDK 受理时为 true。 */
bool server_radio_start(j232_identity_t identity);

/**
 * @brief 更新扫描及建链许可。
 * @param[in] awake 本地 WAKE/READY 已建立。
 * @param[in] scan_window 当前时间落在允许的被动扫描窗内。
 * @return 当前可向 MCU 报告的真实方向能力位。
 */
uint8_t server_radio_update(bool awake, bool scan_window);

/**
 * @brief 检查 Server 服务已经启动，且没有活动扫描或连接广播。
 * @return 可以保留现有连接并把空闲处理交给 SDK 电源管理时为 true。
 */
bool server_radio_can_sleep(void);

/**
 * @brief 取得当前 Server 上行提交参数。
 * @param[in] now_us 单调微秒。
 * @return 包含绑定连接、节点号及最坏发送时限预算。
 */
h21e_server_tx_t server_radio_tx(uint32_t now_us);

/**
 * @brief 消费 SDK 事件并经当前窗口判断能否转发。
 * @param[in,out] server 角色任务独占的窗口和重组状态。
 * @param[out] report 已完整组装的异步报告。
 * @return 产生记录时为 true。
 */
bool server_radio_step(h21e_server_t *server, h21e_record_t *report);

/**
 * @brief 读取当前广播/扫描诊断，供 H21E 控制记录回传 F407。
 * @param[out] out 非空输出。
 */
void server_radio_get_info(h21e_radio_info_t *out);

/**
 * @brief 编码扫描回调、过滤、事件队列和转发的累计计数。
 * @param[out] report 非空输出，仅用于 H21E 串口抓包。
 */
void server_radio_make_scan_diag(h21e_record_t *report);

#endif
