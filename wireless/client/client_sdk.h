/**
 * @file client_sdk.h
 * @brief H2821E Client SSAP 发送适配
 * @details 发现与订阅流程取得真实句柄后装配给 client_set_peer。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#ifndef CLIENT_SDK_H
#define CLIENT_SDK_H

#include "client.h"

typedef struct {
    uint16_t connection; /**< 当前对端的 SDK 连接句柄。 */
    uint16_t property;   /**< 当前链路绑定的 SSAP 属性句柄。 */
    uint8_t client_id;   /**< 本地注册成功的 SSAP 实例编号。 */
} client_sdk_peer_t;

/**
 * @brief 将一条连接关联到 Client 的真实 SSAP 写请求接口。
 * @param[in] peer 地址在整个连接代数内保持有效，身份由连接管理验证。
 * @param[in] max_value 已协商并扣除协议开销后的属性值长度。
 * @return 可传入 client_set_peer 的发送描述符。
 */
h21e_sender_t client_sdk_sender(client_sdk_peer_t *peer, size_t max_value);

#endif
