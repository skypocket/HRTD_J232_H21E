/**
 * @file client_sdk.c
 * @brief Client 到 H2821E SSAP 的发送路径
 * @details 由 SDK 事件泵提供绑定连接句柄和发现得到的属性句柄。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "client_sdk.h"
#include "sle_ssap_client.h"

#include <string.h>

/**
 * @brief 用绑定连接的写属性句柄发出一段 SLE 值。
 * @param[in] context 已配对完成的 client_sdk_peer_t。
 * @param[in] frame 已编码的 SLE 帧，输入仅借用。
 * @param[in] length 属性值实际字节数。
 * @return SDK 受理时为 true，异步返回的写结果独立处理。
 */
static bool write_value(void *context, const uint8_t *frame, size_t length)
{
    const client_sdk_peer_t *peer = context;
    uint8_t data[H21E_SLE_FRAME_MAX];

    if (peer == NULL || peer->property == 0U || length == 0U || length > sizeof(data)) {
        return false;
    }

    memcpy(data, frame, length);
    ssapc_write_param_t request = {
        .handle   = peer->property,
        .type     = SSAP_PROPERTY_TYPE_VALUE,
        .data_len = (uint16_t)length,
        .data     = data};

    return ssapc_write_req(peer->client_id, peer->connection, &request) == ERRCODE_SUCC;
}

/**
 * @brief 无需额外分配内存，描述符借用 SDK 连接表的稳定对象。
 * @param[in] peer 地址在整个连接代数内保持有效，身份由连接管理验证。
 * @param[in] max_value 已协商并扣除协议开销后的属性值长度。
 * @return 可传入 client_set_peer 的发送描述符。
 */
h21e_sender_t client_sdk_sender(client_sdk_peer_t *peer, size_t max_value)
{
    const h21e_sender_t sender = {peer, write_value, max_value};

    return sender;
}
