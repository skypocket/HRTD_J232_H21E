/**
 * @file server_sdk.c
 * @brief Server 到 H2821E SSAP 的通知发送
 * @details 事件泵在真实连接可用后装配发送能力并由窗口层限制提交。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "server_sdk.h"
#include "sle_ssap_server.h"

#include <string.h>

/**
 * @brief 以实际属性值长度向已订阅连接提交 SSAP 通知。
 * @param[in] context 当前已绑定连接的 server_sdk_peer_t。
 * @param[in] frame 借用的已封装 SLE 数据。
 * @param[in] length SDK 应发送的有效值字节数。
 * @return SDK 受理通知时为 true。
 */
static bool notify_value(void *context, const uint8_t *frame, size_t length)
{
    const server_sdk_peer_t *peer = context;
    uint8_t data[H21E_SLE_FRAME_MAX];

    if (peer == NULL || peer->property == 0U || length == 0U || length > sizeof(data)) {
        return false;
    }

    memcpy(data, frame, length);
    ssaps_ntf_ind_t request = {
        .handle    = peer->property,
        .type      = SSAP_PROPERTY_TYPE_VALUE,
        .value_len = (uint16_t)length,
        .value     = data};

    return ssaps_notify_indicate(peer->server_id, peer->connection, &request) == ERRCODE_SUCC;
}

/**
 * @brief 描述符持有稳定的连接对象指针，SDK 适配层负责断链后撤销。
 * @param[in] peer 保存绑定连接及已订阅属性，整个连接代数内保持有效。
 * @param[in] max_value 已扣去 SSAP 协议开销的属性值容量。
 * @return 供 server_submit_data 使用的发送描述符。
 */
h21e_sender_t server_sdk_sender(server_sdk_peer_t *peer, size_t max_value)
{
    const h21e_sender_t sender = {peer, notify_value, max_value};

    return sender;
}
