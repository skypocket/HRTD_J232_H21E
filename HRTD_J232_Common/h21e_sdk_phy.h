/**
 * @file h21e_sdk_phy.h
 * @brief H2821E 高速 SLE PHY 申请
 * @details 两种角色在连接管理回调中共享，记录实际协商结果由 SDK 事件泵负责。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#ifndef H21E_SDK_PHY_H
#define H21E_SDK_PHY_H

#include "sle_connection_manager.h"

/**
 * @brief 在可用连接上申请 4M、帧类型 2、导频 16:1。
 * @param[in] connection SDK 连接句柄。
 * @return SDK 请求结果，成功只表示请求已受理。
 */
errcode_t h21e_sdk_request_phy(uint16_t connection);

/**
 * @brief PHY 更新成功且实际双向已达到申请档时尝试 MCS 8。
 * @param[in] connection 更新回调给出的连接句柄。
 * @param[in] actual 状态成功时有效的 PHY 参数。
 * @param[in] status 原始 PHY 回调结果。
 * @return SDK 的协商或 MCS 请求结果。已回退的 PHY 返回 ERRCODE_INVALID_PARAM。
 */
errcode_t h21e_sdk_apply_mcs(uint16_t connection, const sle_set_phy_t *actual, errcode_t status);

#endif
