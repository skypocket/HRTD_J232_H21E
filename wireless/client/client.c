/**
 * @file client.c
 * @brief 汇集侧模组三路连接路由
 * @details 按连接代数过滤旧回调，依赖 h21e_link 完成分段和重组。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "client.h"

#include <string.h>

/**
 * @brief 校验网络中可专属连接的采集节点号。
 * @param[in] node UART 或绑定关系中的节点号。
 * @return 可映射至三路连接之一时为 true。
 */
static bool valid_node(uint8_t node)
{
    return node >= 1U && node <= CLIENT_NODE_COUNT;
}

/**
 * @brief 只接收同代断链和新代建链，防止迟到的断链回调清除新连接。
 * @param[in,out] client 三路绑定状态。
 * @param[in] node 业务节点号。
 * @param[in] generation 当前 SDK 连接代数。
 * @param[in] sender 非空为建链能力，空为断链。
 * @return 状态事件已应用时为 true。
 */
bool client_set_peer(h21e_client_t *client, uint8_t node,
                     uint32_t generation, const h21e_sender_t *sender)
{
    if (client == NULL || !valid_node(node) || generation == 0U) {
        return false;
    }

    h21e_client_peer_t *peer = &client->peers[node - 1U];

    if (sender == NULL) {
        if (!peer->online || generation != peer->generation) {
            return false;
        }

        peer->online = false;
        memset(&peer->assembly, 0, sizeof(peer->assembly));
        return true;
    }

    if (sender->submit == NULL || h21e_generation_stale(peer->generation, generation) ||
        (!peer->online && generation == peer->generation)) {
        return false;
    }

    if (generation != peer->generation) {
        memset(&peer->assembly, 0, sizeof(peer->assembly));
    }

    peer->generation = generation;
    peer->sender     = *sender;
    peer->online     = true;
    return true;
}

/**
 * @brief 只接受本地汇集地址的消息，组地址必须具备广播适配接口。
 * @param[in] client 连接路由表。
 * @param[in] request 业务发送请求。
 * @return 区分本地拒绝、部分提交及全部提交。
 */
h21e_send_outcome_t client_submit_data(const h21e_client_t *client, const h21e_record_t *request)
{
    if (client == NULL || request == NULL) {
        return H21E_SEND_REJECTED;
    }
    const uint8_t *payload = request->payload;

    if (request->type != H21E_DATA_TX || request->token == 0U ||
        request->length < H21E_TX_HEADER || payload[6] != 0U ||
        (payload[0] | payload[1] | payload[2] | payload[3]) != 0U) {
        return H21E_SEND_REJECTED;
    }

    uint8_t node = payload[7];

    if (node == CLIENT_GROUP_DESTINATION) {
        return h21e_submit_record(&client->broadcast, request);
    }

    if (!valid_node(node)) {
        return H21E_SEND_REJECTED;
    }

    const h21e_client_peer_t *peer = &client->peers[node - 1U];

    return peer->online ? h21e_submit_record(&peer->sender, request) : H21E_SEND_REJECTED;
}

/**
 * @brief 只在 UART 帧头、CRC 和令牌通过检查后调用发送路由，每条记录生成一次结果。
 * @param[in,out] client 当前运行的事件泵状态。
 * @param[in] byte UART 输入流下一字节。
 * @param[out] report 合法发送请求对应的终态。
 * @return 成功完成请求处理时为 true，发送失败也生成报告。
 */
bool client_receive_uart(h21e_client_t *client, uint8_t byte, h21e_record_t *report)
{
    h21e_record_t request = {0};

    if (client == NULL || report == NULL || !h21e_receive_uart(&client->uart, byte, &request) ||
        request.type != H21E_DATA_TX || request.token == 0U) {
        return false;
    }

    h21e_send_outcome_t outcome = client_submit_data(client, &request);

    h21e_make_tx_result(report, request.token, outcome);
    return true;
}

/**
 * @brief 仅在连接代数和地址均匹配时向对应重组槽写入数据。
 * @param[in,out] client 三路接收状态。
 * @param[in] node 绑定的来源节点号。
 * @param[in] generation 回调对应的连接代数。
 * @param[in] frame SSAP 值视图和到达时间。
 * @param[out] report 收齐时写入 DATA_RX。
 * @return 收齐并形成 UART 记录时为 true。
 */
bool client_receive_value(h21e_client_t *client, uint8_t node, uint32_t generation,
                          const h21e_client_rx_t *frame, h21e_record_t *report)
{
    h21e_segment_t segment = {0};

    if (client == NULL || frame == NULL || report == NULL || !valid_node(node)) {
        return false;
    }

    h21e_client_peer_t *peer = &client->peers[node - 1U];

    if (!peer->online || peer->generation != generation ||
        !h21e_decode_segment(frame->data, frame->length, &segment) ||
        segment.source != node || segment.destination != 0U) {
        return false;
    }

    return h21e_reassemble(&peer->assembly, &segment, frame->now_us, report);
}
