/**
 * @file server_sdk.h
 * @brief H2821E Server SSAP 发送适配
 * @details 通知句柄由服务注册取得，已绑定连接必须已完成通知订阅。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#ifndef SERVER_SDK_H
#define SERVER_SDK_H

#include "server.h"

typedef struct {
    uint16_t connection; /**< 当前对端的 SDK 连接句柄。 */
    uint16_t property;   /**< 当前链路绑定的 SSAP 属性句柄。 */
    uint8_t server_id;   /**< 本地注册成功的 SSAP 实例编号。 */
} server_sdk_peer_t;

/**
 * @brief 生成该连接的 SDK 通知提交能力。
 * @param[in] peer 保存绑定连接及已订阅属性，整个连接代数内保持有效。
 * @param[in] max_value 已扣去 SSAP 协议开销的属性值容量。
 * @return 供 server_submit_data 使用的发送描述符。
 */
h21e_sender_t server_sdk_sender(server_sdk_peer_t *peer, size_t max_value);

#endif
