/**
 * @file h21e_sdk_phy.c
 * @brief 高速档位连接管理适配
 * @details 参数来自 H2821E SDK 的枚举，MCS 调用推迟到 PHY 更新回调。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "h21e_sdk_phy.h"

#include <stddef.h>

/**
 * @brief 使用同一分辨率配置双向 PHY，保留 SDK 默认反馈类型。
 * @param[in] connection SDK 连接句柄。
 * @return SDK 请求结果，成功只表示请求已受理。
 */
errcode_t h21e_sdk_request_phy(uint16_t connection)
{
    sle_set_phy_t param = {
        .tx_format        = SLE_RADIO_FRAME_2,
        .rx_format        = SLE_RADIO_FRAME_2,
        .tx_phy           = SLE_PHY_4M,
        .rx_phy           = SLE_PHY_4M,
        .tx_pilot_density = SLE_PHY_PILOT_DENSITY_16_TO_1,
        .rx_pilot_density = SLE_PHY_PILOT_DENSITY_16_TO_1};

    return sle_set_phy_param(connection, &param);
}

/**
 * @brief 只在实际协商满足高速档约束后设置 MCS，保留真实失败码。
 * @param[in] connection 已由事件泵关联到当前代数的连接。
 * @param[in] actual 连接更新得到的 PHY 参数。
 * @param[in] status SDK PHY 更新结果。
 * @return SDK MCS 结果或前序参数、协商错误码。
 */
errcode_t h21e_sdk_apply_mcs(uint16_t connection, const sle_set_phy_t *actual, errcode_t status)
{
    const uint8_t mcs_qpsk_one = 8U;

    if (status != ERRCODE_SUCC) {
        return status;
    }

    if (actual == NULL || actual->tx_format != SLE_RADIO_FRAME_2 ||
        actual->rx_format != SLE_RADIO_FRAME_2 || actual->tx_phy != SLE_PHY_4M ||
        actual->rx_phy != SLE_PHY_4M || actual->tx_pilot_density != SLE_PHY_PILOT_DENSITY_16_TO_1 ||
        actual->rx_pilot_density != SLE_PHY_PILOT_DENSITY_16_TO_1) {
        return ERRCODE_INVALID_PARAM;
    }

    return sle_set_mcs(connection, mcs_qpsk_one);
}
