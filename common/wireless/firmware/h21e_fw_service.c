/**
 * @file h21e_fw_service.c
 * @brief Hi2821E SLE 公共服务描述和链路报告
 * @details 两个独立 SDK 使用相同的 UUID 表示和物理地址过滤。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "h21e_fw_service.h"

#include <string.h>

/**
 * @brief SDK 的 16 位 UUID 在数组高端两个字节按低位在前表示。
 * @param[in] id 服务或属性 UUID。
 * @return 适用于 BSP SSAP 库的 UUID 对象。
 */
sle_uuid_t h21e_fw_uuid(uint16_t id)
{
    sle_uuid_t uuid = {.len = 2U};

    uuid.uuid[SLE_UUID_LEN - 2U] = (uint8_t)id;
    uuid.uuid[SLE_UUID_LEN - 1U] = (uint8_t)(id >> 8);
    return uuid;
}

/**
 * @brief 仅接受实际 UUID 长度为 2 的服务或属性，避免服务表中其它值误匹配。
 * @param[in] uuid SDK 结构地址。
 * @param[in] id 预期服务或属性 UUID。
 * @return 完全一致时为 true。
 */
bool h21e_fw_uuid_is(const sle_uuid_t *uuid, uint16_t id)
{
    sle_uuid_t expected = h21e_fw_uuid(id);

    return uuid->len == expected.len &&
           memcmp(uuid->uuid + SLE_UUID_LEN - 2U, expected.uuid + SLE_UUID_LEN - 2U, 2U) == 0;
}

/**
 * @brief 将地址类型作为绑定身份的一部分，禁止默认空配置误连接。
 * @param[in] expected 安装配置中的目标地址。
 * @param[in] actual SDK 回调中的来源地址。
 * @return 匹配且未使用保留全零地址时为 true。
 */
bool h21e_fw_addr_is(const sle_addr_t *expected, const sle_addr_t *actual)
{
    return h21e_fw_addr_configured(expected) && expected->type == actual->type &&
           memcmp(expected->addr, actual->addr, SLE_ADDR_LEN) == 0;
}

/**
 * @brief 过滤留给安装阶段填写的空地址。
 * @param[in] address 安装配置地址。
 * @return 非全零地址时为 true。
 */
bool h21e_fw_addr_configured(const sle_addr_t *address)
{
    static const uint8_t s_empty[SLE_ADDR_LEN];

    return memcmp(address->addr, s_empty, sizeof(s_empty)) != 0;
}

/**
 * @brief 通过地址独立的连接代数通知 MCU 清理过期的提交上下文。
 * @param[out] report 输出记录。
 * @param[in] state 链路是否已可用。
 * @param[in] reason SDK 事件的原因字节。
 * @param[in] generation 当前连接运行代数。
 */
void h21e_fw_link_report(h21e_record_t *report, bool state, uint8_t reason, uint32_t generation)
{
    report->type       = H21E_LINK_STATE;
    report->token      = 0U;
    report->length     = 6U;
    report->payload[0] = state ? 1U : 0U;
    report->payload[1] = reason;

    for (unsigned int i = 0U; i < sizeof(generation); ++i) {
        report->payload[2U + i] = (uint8_t)(generation >> (i * 8U));
    }
}
