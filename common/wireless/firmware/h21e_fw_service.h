/**
 * @file h21e_fw_service.h
 * @brief 两端共享的 SLE 服务边界
 * @details 台架服务和属性使用同一标准 UUID 布局，安装层只接受预绑定对端。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#ifndef H21E_FW_SERVICE_H
#define H21E_FW_SERVICE_H

#include "h21e_fw_events.h"
#include "sle_ssap_stru.h"

enum {
    HRTD_J232_SLE_SERVICE       = 0x2222U,
    HRTD_J232_SLE_VALUE         = 0x2323U,
    HRTD_J232_SLE_MTU           = 520U,
    HRTD_J232_SLE_VALUE_RESERVE = 8U,
    HRTD_J232_SLE_APP_DATA      = 0xFFU
};

/**
 * @brief 生成 SDK 两字节 UUID 的结构表示。
 * @param[in] id 服务或属性 UUID。
 * @return 适用于 BSP SSAP 库的 UUID 对象。
 */
sle_uuid_t h21e_fw_uuid(uint16_t id);

/**
 * @brief 匹配 SDK 回调提供的两字节 UUID。
 * @param[in] uuid SDK 结构地址。
 * @param[in] id 预期服务或属性 UUID。
 * @return 完全一致时为 true。
 */
bool h21e_fw_uuid_is(const sle_uuid_t *uuid, uint16_t id);

/**
 * @brief 按地址类型和硬件地址匹配安装绑定。
 * @param[in] expected 安装配置中的目标地址。
 * @param[in] actual SDK 回调中的来源地址。
 * @return 匹配且未使用保留全零地址时为 true。
 */
bool h21e_fw_addr_is(const sle_addr_t *expected, const sle_addr_t *actual);

/**
 * @brief 验证安装地址已填写。
 * @param[in] address 安装配置地址。
 * @return 非全零地址时为 true。
 */
bool h21e_fw_addr_configured(const sle_addr_t *address);

/**
 * @brief 组装串口 LINK_STATE 报告。
 * @param[out] report 输出记录。
 * @param[in] state 链路是否已可用。
 * @param[in] reason SDK 事件的原因字节。
 * @param[in] generation 当前连接运行代数。
 */
void h21e_fw_link_report(h21e_record_t *report, bool state, uint8_t reason, uint32_t generation);

#endif
