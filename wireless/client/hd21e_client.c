/**
 * @file hd21e_client.c
 * @brief HD-21E Client 角色状态、队列和 PPS 调度实现
 * @details 复用 client.c 的连接路由与重组，在角色任务中维护每节点独立发送队列、
 *          组广播队列和 UART 上报队列。所有发送提交都受 PPS 命令窗约束。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版，按 H21E 分册第 10 节建立。
 */
#include "hd21e_client.h"
#include "j232_transfer.h"
#include "j232_endian.h"

#include <string.h>

enum {
    HD21E_PLAN_OPEN_US      = 650000U,
    HD21E_PLAN_CLOSE_US     = 700000U,
    HD21E_COMMAND_OPEN_US   = 710000U,
    HD21E_COMMAND_CLOSE_US  = 940000U,
    HD21E_ROUND_US          = 1000000U,
    HD21E_COMPACT_PLAN      = 0x11U,
    HD21E_COMPACT_RECORD    = 0x12U,
    HD21E_PLAN_COMMAND_SIZE = 8U,
    HD21E_PLAN_UPLOAD_SIZE  = 12U,
    HD21E_RECORD_SIZE       = 32U,
    HD21E_GROUP_DESTINATION = 255U
};

/**
 * @brief 向 UART 上报队列压入一条记录。
 * @param[in,out] ctx 角色对象。
 * @param[in] report 待上报记录。
 * @return 入队成功为 true；队列满时丢弃并计数。
 */
static bool report_push(hd21e_client_t *ctx, const h21e_record_t *report)
{
    if (ctx->report_count == HD21E_CLIENT_REPORT_DEPTH) {
        ++ctx->reports_dropped;
        return false;
    }

    ctx->reports[ctx->report_tail] = *report;
    ctx->report_tail               = (uint8_t)((ctx->report_tail + 1U) % HD21E_CLIENT_REPORT_DEPTH);
    ++ctx->report_count;
    return true;
}

/**
 * @brief 读取 DATA_TX 的窗口编号。
 * @param[in] record DATA_TX 记录。
 * @return 小端窗口编号。
 */
static uint32_t record_window(const h21e_record_t *record)
{
    return (uint32_t)record->payload[0] | ((uint32_t)record->payload[1] << 8U) |
           ((uint32_t)record->payload[2] << 16U) | ((uint32_t)record->payload[3] << 24U);
}

/**
 * @brief 构造 Client 发往节点的 DATA_TX 记录。
 * @param[in] msg 业务消息。
 * @param[in] destination 目的地址。
 * @param[in] token 发送令牌。
 * @param[out] record 完整记录。
 * @return 参数合法时为 true。
 * @note Client 使用 window_id=0、源地址=0（汇集端）。
 */
static bool make_data_tx(const hd21e_msg_t *msg, uint8_t destination,
                         uint32_t token, h21e_record_t *record)
{
    if (msg == NULL || record == NULL || token == 0U || msg->data == NULL ||
        msg->length == 0U || msg->length > H21E_BUSINESS_MAX) {
        return false;
    }

    record->type   = H21E_DATA_TX;
    record->token  = token;
    record->length = (uint16_t)(H21E_TX_HEADER + msg->length);
    j232_write_le32(record->payload, 0U);
    record->payload[4]  = (uint8_t)msg->session;
    record->payload[5]  = (uint8_t)(msg->session >> 8U);
    record->payload[6]  = 0U;
    record->payload[7]  = destination;
    record->payload[8]  = (uint8_t)msg->message_id;
    record->payload[9]  = (uint8_t)(msg->message_id >> 8U);
    record->payload[10] = (uint8_t)msg->length;
    record->payload[11] = (uint8_t)(msg->length >> 8U);
    memcpy(record->payload + H21E_TX_HEADER, msg->data, msg->length);
    return true;
}

/**
 * @brief 把一条 DATA_TX 记录放入节点或广播队列。
 * @param[in,out] ctx 对象。
 * @param[in] record 完整记录，内容复制。
 * @param[in] node 目的节点或 255 表示广播。
 * @param[in] deadline_us 最晚提交时间。
 * @return OK 或 EBUSY。
 */
static status_t enqueue_record(hd21e_client_t *ctx, const h21e_record_t *record,
                               uint8_t node, uint64_t deadline_us)
{
    if (node == HD21E_GROUP_DESTINATION) {
        if (ctx->group_count == HD21E_CLIENT_TX_DEPTH) {
            return EBUSY;
        }

        uint8_t index = (uint8_t)((ctx->group_head + ctx->group_count) %
                                  HD21E_CLIENT_TX_DEPTH);

        ctx->group_tx[index].record      = *record;
        ctx->group_tx[index].deadline_us = deadline_us;
        ++ctx->group_count;
        ++ctx->tx_queued;
        return OK;
    }

    if (node < 1U || node > HD21E_CLIENT_PEER_DEPTH) {
        return EINVAL;
    }

    uint8_t node_index = (uint8_t)(node - 1U);

    if (ctx->peer_count[node_index] == HD21E_CLIENT_TX_DEPTH) {
        return EBUSY;
    }

    uint8_t slot = (uint8_t)((ctx->peer_head[node_index] + ctx->peer_count[node_index]) %
                             HD21E_CLIENT_TX_DEPTH);

    ctx->peer_tx[node_index][slot].record      = *record;
    ctx->peer_tx[node_index][slot].deadline_us = deadline_us;
    ++ctx->peer_count[node_index];
    ++ctx->tx_queued;
    return OK;
}

/**
 * @brief 将一条 DATA_TX 交给现有路由，返回本地拒绝、部分或全部提交。
 * @param[in,out] ctx 对象。
 * @param[in] record 待提交记录。
 * @return 路由结果。
 */
static h21e_send_outcome_t submit_record(hd21e_client_t *ctx, const h21e_record_t *record)
{
    return client_submit_data(&ctx->route, record);
}

/**
 * @brief 处理队首过期或提交，并在终态时生成 TX_RESULT。
 * @param[in,out] ctx 对象。
 * @param[in] node_index 对端队列下标，从零开始。
 * @param[in] now_us 当前时间。
 * @param[in] allow_send 当前窗口是否允许提交。
 * @param[out] popped 成功消费一项时为 true。
 * @return 队列不为空且队首仍应等待时为 false。
 * @note 本地路由拒绝（例如目标暂时离线）保留到 deadline，避免丢业务。
 */
static bool advance_peer_queue(hd21e_client_t *ctx, uint8_t node_index,
                               uint64_t now_us, bool allow_send, bool *popped)
{
    *popped = false;
    if (ctx->peer_count[node_index] == 0U) {
        return false;
    }

    hd21e_client_tx_t *item = &ctx->peer_tx[node_index][ctx->peer_head[node_index]];

    if (now_us > item->deadline_us) {
        h21e_record_t report = {0};

        h21e_make_tx_result(&report, item->record.token, H21E_SEND_REJECTED);
        (void)report_push(ctx, &report);
        ctx->peer_head[node_index] = (uint8_t)((ctx->peer_head[node_index] + 1U) %
                                               HD21E_CLIENT_TX_DEPTH);
        --ctx->peer_count[node_index];
        ++ctx->tx_rejected;
        *popped = true;
        return true;
    }

    if (!allow_send) {
        return false;
    }

    h21e_send_outcome_t outcome = submit_record(ctx, &item->record);

    if (outcome == H21E_SEND_REJECTED) {
        return false;
    }

    h21e_record_t report = {0};

    h21e_make_tx_result(&report, item->record.token, outcome);
    (void)report_push(ctx, &report);
    ctx->peer_head[node_index] = (uint8_t)((ctx->peer_head[node_index] + 1U) %
                                           HD21E_CLIENT_TX_DEPTH);
    --ctx->peer_count[node_index];
    ++ctx->tx_sent;
    *popped = true;
    return true;
}

/**
 * @brief 仅在紧凑帧指定的共同秒和对应广播子窗内提交。
 * @param[in,out] ctx 非空 Client，需已装配 PWM 与广播回调。
 * @param[in] record 已按紧凑帧长度校验的记录，借用至提交返回。
 * @param[in] epoch 当前 PPS 纪元，无纪元时可为空。
 * @param[in] now_us 当前本地单调微秒。
 * @return SDK 接受整条广播后返回 H21E_SEND_ACCEPTED；其余保留待调度。
 */
static h21e_send_outcome_t submit_compact(hd21e_client_t *ctx, const h21e_record_t *record,
                                          const timing_epoch_t *epoch, uint64_t now_us)
{
    if (ctx->cfg.compact_send == NULL || ctx->cfg.pps == NULL ||
        ctx->cfg.pps->state != HD21E_PPS_RUNNING || epoch == NULL ||
        !epoch->second_valid || now_us < epoch->pps_mono_us) {
        return H21E_SEND_REJECTED;
    }
    const uint8_t *bytes = record->payload;
    uint32_t round       = (uint32_t)bytes[3] | ((uint32_t)bytes[4] << 8U) |
                           ((uint32_t)bytes[5] << 16U) | ((uint32_t)bytes[6] << 24U);
    bool plan            = bytes[0] == HD21E_COMPACT_PLAN;
    uint32_t open        = plan ? HD21E_PLAN_OPEN_US : HD21E_COMMAND_OPEN_US;
    uint32_t end         = plan ? HD21E_PLAN_CLOSE_US : HD21E_COMMAND_CLOSE_US;
    uint64_t offset      = now_us - epoch->pps_mono_us;
    if (round != epoch->second || offset < open || offset >= end) {
        return H21E_SEND_REJECTED;
    }
    return ctx->cfg.compact_send(record, epoch->pps_mono_us + end) ? H21E_SEND_ACCEPTED : H21E_SEND_REJECTED;
}

/**
 * @brief 按共同秒推进组广播队列，并在受理或过期后回复原始令牌。
 * @param[in,out] ctx 非空 Client 对象。
 * @param[in] epoch 当前共同秒，可空或失效，紧凑帧须同轮。
 * @param[in] now_us 同一时基的单调微秒。
 * @param[in] allow_send 当前处于某个组广播窗口。
 * @param[out] popped 非空，队首被消费时置 true。
 * @return 产生队列终态时为 true，未受理的首项保留至提交期限。
 */
static bool advance_group_queue(hd21e_client_t *ctx, const timing_epoch_t *epoch,
                                uint64_t now_us, bool allow_send, bool *popped)
{
    *popped = false;
    if (ctx->group_count == 0U) {
        return false;
    }

    hd21e_client_tx_t *item = &ctx->group_tx[ctx->group_head];

    if (now_us > item->deadline_us) {
        h21e_record_t report = {0};

        h21e_make_tx_result(&report, item->record.token, H21E_SEND_REJECTED);
        (void)report_push(ctx, &report);
        ctx->group_head = (uint8_t)((ctx->group_head + 1U) % HD21E_CLIENT_TX_DEPTH);
        --ctx->group_count;
        ++ctx->tx_rejected;
        *popped = true;
        return true;
    }

    if (!allow_send) {
        return false;
    }

    h21e_send_outcome_t outcome = item->record.type == H21E_COMPACT_TX ? submit_compact(ctx, &item->record, epoch, now_us) : submit_record(ctx, &item->record);

    if (outcome == H21E_SEND_REJECTED) {
        return false;
    }

    h21e_record_t report = {0};

    h21e_make_tx_result(&report, item->record.token, outcome);
    (void)report_push(ctx, &report);
    ctx->group_head = (uint8_t)((ctx->group_head + 1U) % HD21E_CLIENT_TX_DEPTH);
    --ctx->group_count;
    ++ctx->tx_sent;
    *popped = true;
    return true;
}

/**
 * @brief 初始化角色对象。
 * @param[out] ctx 对象。
 * @param[in] cfg 平台回调，可为空。
 * @return OK 或 EINVAL。
 */
status_t hd21e_client_init(hd21e_client_t *ctx, const hd21e_client_cfg_t *cfg)
{
    if (ctx == NULL) {
        return EINVAL;
    }

    memset(ctx, 0, sizeof(*ctx));
    if (cfg != NULL) {
        ctx->cfg = *cfg;
    }

    return OK;
}

/**
 * @brief 标记运行状态。
 * @param[in,out] ctx 对象。
 * @return OK 或 EINVAL。
 */
status_t hd21e_client_start(hd21e_client_t *ctx)
{
    if (ctx == NULL) {
        return EINVAL;
    }

    ctx->started = true;
    return OK;
}

/**
 * @brief 查询节点状态。
 * @param[in] ctx 对象。
 * @param[in] node_id 节点地址。
 * @param[out] out 状态。
 * @return OK、EINVAL 或 EAGAIN。
 */
status_t hd21e_client_peer_get(const hd21e_client_t *ctx, uint8_t node_id,
                               hd21e_peer_t *out)
{
    if (ctx == NULL || out == NULL || node_id < 1U || node_id > HD21E_CLIENT_PEER_DEPTH) {
        return EINVAL;
    }

    const h21e_client_peer_t *peer = &ctx->route.peers[node_id - 1U];

    if (!peer->online) {
        return EAGAIN;
    }

    *out = (hd21e_peer_t){
        .node_id    = node_id,
        .generation = peer->generation,
        .max_value  = (uint16_t)peer->sender.max_value,
        .subscribed = peer->online,
        .online     = peer->online,
        .queued     = ctx->peer_count[node_id - 1U]};
    return OK;
}

/**
 * @brief 提交单节点消息。
 * @param[in,out] ctx 对象。
 * @param[in] node_id 节点。
 * @param[in] msg 消息。
 * @param[in] deadline_us 截止时间。
 * @return OK、EINVAL、EAGAIN 或 EBUSY。
 */
status_t hd21e_client_submit_one(hd21e_client_t *ctx, uint8_t node_id,
                                 const hd21e_msg_t *msg, uint64_t deadline_us)
{
    if (ctx == NULL || msg == NULL || node_id < 1U || node_id > HD21E_CLIENT_PEER_DEPTH) {
        return EINVAL;
    }

    if (!ctx->route.peers[node_id - 1U].online) {
        return EAGAIN;
    }

    h21e_record_t record = {0};

    ++ctx->next_token;
    if (ctx->next_token == 0U) {
        ++ctx->next_token;
    }

    if (!make_data_tx(msg, node_id, ctx->next_token, &record)) {
        return EINVAL;
    }

    return enqueue_record(ctx, &record, node_id, deadline_us);
}

/**
 * @brief 提交组广播消息。
 * @param[in,out] ctx 对象。
 * @param[in] mask 目标掩码。
 * @param[in] msg 消息。
 * @param[in] deadline_us 截止时间。
 * @return OK、EINVAL 或 EBUSY。
 */
status_t hd21e_client_submit_group(hd21e_client_t *ctx, uint8_t mask,
                                   const hd21e_msg_t *msg, uint64_t deadline_us)
{
    if (ctx == NULL || msg == NULL || mask == 0U || (mask & 0xF8U) != 0U) {
        return EINVAL;
    }

    h21e_record_t record = {0};

    ++ctx->next_token;
    if (ctx->next_token == 0U) {
        ++ctx->next_token;
    }

    if (!make_data_tx(msg, HD21E_GROUP_DESTINATION, ctx->next_token, &record)) {
        return EINVAL;
    }

    return enqueue_record(ctx, &record, HD21E_GROUP_DESTINATION, deadline_us);
}

/**
 * @brief 接收 SDK 通知并尝试重组。
 * @param[in,out] ctx 对象。
 * @param[in] rx 节点事件。
 * @return OK、EAGAIN 或 EINVAL。
 */
status_t hd21e_client_push_rx(hd21e_client_t *ctx, const hd21e_rx_t *rx)
{
    if (ctx == NULL || rx == NULL || rx->data == NULL || rx->length == 0U) {
        return EINVAL;
    }

    h21e_client_rx_t frame = {
        .data   = rx->data,
        .length = rx->length,
        .now_us = rx->now_us};
    h21e_record_t report = {0};

    if (client_receive_value(&ctx->route, rx->node, rx->generation, &frame, &report)) {
        (void)report_push(ctx, &report);
        return OK;
    }

    return EAGAIN;
}

/**
 * @brief 判断当前 PPS 偏移是否落在命令窗内。
 * @param[in] epoch PPS 观测。
 * @param[in] now_us 当前时间。
 * @param[out] group_ok 组广播窗口是否可用。
 * @param[out] one_ok 单播窗口是否可用。
 * @return 有效时返回 true。
 */
static bool window_state(const timing_epoch_t *epoch, uint64_t now_us,
                         bool *group_ok, bool *one_ok)
{
    *group_ok = false;
    *one_ok   = false;

    if (epoch == NULL || !epoch->phase_valid || !epoch->second_valid ||
        now_us < epoch->pps_mono_us) {
        return false;
    }

    uint64_t elapsed = now_us - epoch->pps_mono_us;

    if (elapsed >= HD21E_ROUND_US) {
        return false;
    }

    uint32_t offset = (uint32_t)elapsed;

    *one_ok   = offset >= HD21E_COMMAND_OPEN_US && offset < HD21E_COMMAND_CLOSE_US;
    *group_ok = (offset >= HD21E_PLAN_OPEN_US && offset < HD21E_PLAN_CLOSE_US) || *one_ok;
    return true;
}

/**
 * @brief 推进平台事件、过期回收和按窗口发送。
 * @param[in,out] ctx 对象。
 * @param[in] epoch PPS 观测。
 * @param[in] now_us 当前时间。
 * @param[in] budget 预算。
 * @return 下一次期限。
 */
uint64_t hd21e_client_tick(hd21e_client_t *ctx, const timing_epoch_t *epoch,
                           uint64_t now_us, unsigned budget)
{
    if (ctx == NULL || !ctx->started || budget == 0U) {
        return UINT64_MAX;
    }

    h21e_record_t report = {0};

    if (ctx->cfg.radio_step != NULL &&
        ctx->cfg.radio_step(ctx->cfg.ctx, &ctx->route, &report)) {
        (void)report_push(ctx, &report);
    }

    bool group_ok     = false;
    bool one_ok       = false;
    bool timed        = window_state(epoch, now_us, &group_ok, &one_ok);
    unsigned int used = 0U;

    for (uint8_t node = 0U; node < HD21E_CLIENT_PEER_DEPTH && used < budget; ++node) {
        if (one_ok) {
            bool popped = false;

            while (ctx->peer_count[node] != 0U && used < budget) {
                if (!advance_peer_queue(ctx, node, now_us, true, &popped) && !popped) {
                    break;
                }
                ++used;
                if (!popped) {
                    break;
                }
            }
        } else if (ctx->peer_count[node] != 0U) {
            (void)advance_peer_queue(ctx, node, now_us, false, &(bool){false});
        }
    }

    if (group_ok && ctx->group_count != 0U) {
        bool popped = false;

        while (ctx->group_count != 0U && used < budget) {
            if (!advance_group_queue(ctx, epoch, now_us, true, &popped) && !popped) {
                break;
            }
            ++used;
            if (!popped) {
                break;
            }
        }
    } else if (ctx->group_count != 0U) {
        (void)advance_group_queue(ctx, epoch, now_us, false, &(bool){false});
    }

    bool pending = ctx->group_count != 0U;

    for (uint8_t node = 0U; node < HD21E_CLIENT_PEER_DEPTH; ++node) {
        pending = pending || ctx->peer_count[node] != 0U;
    }

    if (!pending) {
        return UINT64_MAX;
    }

    if (!timed || !epoch->phase_valid || !epoch->second_valid) {
        return UINT64_MAX;
    }

    uint64_t elapsed = now_us - epoch->pps_mono_us;

    if (elapsed >= HD21E_ROUND_US) {
        return UINT64_MAX;
    }

    uint32_t offset    = (uint32_t)elapsed;
    bool group_pending = ctx->group_count != 0U;
    bool node_pending  = false;
    uint32_t next      = HD21E_ROUND_US + HD21E_PLAN_OPEN_US;

    for (uint8_t node = 0U; node < HD21E_CLIENT_PEER_DEPTH; ++node) {
        node_pending = node_pending || ctx->peer_count[node] != 0U;
    }

    if (group_pending && offset < HD21E_PLAN_OPEN_US) {
        next = HD21E_PLAN_OPEN_US;
    } else if (node_pending && offset < HD21E_COMMAND_OPEN_US) {
        next = HD21E_COMMAND_OPEN_US;
    } else if ((group_pending || node_pending) && offset >= HD21E_COMMAND_OPEN_US) {
        next = HD21E_ROUND_US + HD21E_PLAN_OPEN_US;
    } else if (group_pending && offset >= HD21E_PLAN_OPEN_US) {
        next = HD21E_COMMAND_OPEN_US;
    }

    return epoch->pps_mono_us + next;
}

/**
 * @brief 对 Client 的 DATA_TX 验证窗口与目标，并把发送内容复制到本地队列。
 * @param[in,out] ctx 非空角色对象，调用者持有。
 * @param[in] request 非空记录，入队成功后调用者可复用。
 * @param[in] now_us 当前单调微秒，作为一秒排队期限的起点。
 * @return 队列受理结果；拒绝有效请求时尽量保留 TX_RESULT。
 */
static status_t feed_data_record(hd21e_client_t *ctx, const h21e_record_t *request,
                                 uint64_t now_us)
{
    if (request->type != H21E_DATA_TX || request->token == 0U ||
        request->length < H21E_TX_HEADER) {
        return OK;
    }

    if (record_window(request) != 0U) {
        h21e_record_t report = {0};

        h21e_make_tx_result(&report, request->token, H21E_SEND_REJECTED);
        (void)report_push(ctx, &report);
        return EINVAL;
    }

    uint8_t node = request->payload[7];

    if (node != HD21E_GROUP_DESTINATION &&
        (node < 1U || node > HD21E_CLIENT_PEER_DEPTH)) {
        h21e_record_t report = {0};

        h21e_make_tx_result(&report, request->token, H21E_SEND_REJECTED);
        (void)report_push(ctx, &report);
        return EINVAL;
    }

    /* 授权传输按块等待对端回复，使用已建立的单播连接，普通命令仍按 PPS 窗口排队。 */
    const uint8_t *msg = request->payload + H21E_TX_HEADER;
    if (request->length >= H21E_TX_HEADER + 12U && msg[0] == 1U && j232_transfer_request(msg[1])) {
        const uint8_t op       = msg[1];
        const uint16_t session = j232_read_le16(request->payload + 4);
        const uint16_t len     = j232_read_le16(msg + 2);
        const uint32_t id      = len >= 4U && request->length >= H21E_TX_HEADER + 16U ? j232_read_le32(msg + 12) : 0U;
        if (now_us >= ctx->transfer_until) ctx->transfer_node = 0U;
        const bool same            = ctx->transfer_node == node && ctx->transfer_session == session && id == ctx->transfer_id;
        const bool opening         = (op == J232_GRANT && len == 12U) || (op == J232_BEGIN && len == 16U);
        const bool probe = (op >= J232_ECHO && op <= J232_SET) || op == J232_ID_GET || op == J232_ID_SET;
        const bool valid = op == J232_ECHO ? (len > 0U && len <= J232_BLOCK) :
                           op == J232_SET ? len == J232_SETTINGS_BYTES :
                           op == J232_ID_SET ? len == J232_ID_SET_BYTES : len == 0U;
        const bool query           = (probe && valid && !ctx->transfer_node) || ((op == J232_OFFER || op == J232_INFO) && len == 0U);
        const bool permitted       = query || (!probe && id != 0U && (same || (opening && !ctx->transfer_node)));
        h21e_send_outcome_t result = H21E_SEND_REJECTED;
        if (permitted && node >= 1U && node <= HD21E_CLIENT_PEER_DEPTH && session &&
            request->length == H21E_TX_HEADER + 12U + len && j232_read_le16(request->payload + 10) == 12U + len) {
            result = client_submit_data(&ctx->route, request);
            if (result == H21E_SEND_ACCEPTED && !query) {
                ctx->transfer_node    = op == J232_CLOSE ? 0U : node;
                ctx->transfer_session = session;
                ctx->transfer_id      = id;
                ctx->transfer_until   = now_us + J232_IDLE_US;
            }
        }
        h21e_record_t report = {0};
        h21e_make_tx_result(&report, request->token, result);
        (void)report_push(ctx, &report);
        return result == H21E_SEND_ACCEPTED ? OK : EBUSY;
    }
    status_t status = enqueue_record(ctx, request, node, now_us + 1000000U);

    if (status != OK) {
        h21e_record_t report = {0};

        h21e_make_tx_result(&report, request->token, H21E_SEND_REJECTED);
        (void)report_push(ctx, &report);
    }

    return status;
}

/**
 * @brief 执行带长度校验的 PPS 启停请求。
 * @param[in,out] pps 可空 PPS 实例，空表示板级未装配输出。
 * @param[in] request 非空记录，类型已确认为 START 或 STOP。
 * @return 布防或停止状态，正文非法返回 EINVAL。
 */
static status_t apply_pps_control(hd21e_pps_t *pps, const h21e_record_t *request)
{
    if (pps == NULL) {
        return EUNSUP;
    }
    if (request->type == H21E_PPS_STOP) {
        return request->length == 0U ? hd21e_pps_stop(pps) : EINVAL;
    }
    if (request->length != 8U) {
        return EINVAL;
    }

    const uint8_t *body = request->payload;
    uint16_t domain     = (uint16_t)((uint16_t)body[0] | ((uint16_t)body[1] << 8U));
    uint32_t second     = (uint32_t)body[2] | ((uint32_t)body[3] << 8U) |
                          ((uint32_t)body[4] << 16U) | ((uint32_t)body[5] << 24U);
    uint16_t width      = (uint16_t)((uint16_t)body[6] | ((uint16_t)body[7] << 8U));
    return hd21e_pps_start(pps, domain, second, width);
}

/**
 * @brief 为 PPS 控制保留应答再执行，避免主控因队列满而收到无应答的启动。
 * @param[in,out] ctx 非空角色对象，状态机与 UART 同任务。
 * @param[in] request 非空 PPS 控制记录，token 须非零。
 * @return 执行结果或 EBUSY；非法查询正文不产生状态报告。
 */
static status_t feed_pps_record(hd21e_client_t *ctx, const h21e_record_t *request)
{
    if (request->token == 0U) {
        return EINVAL;
    }
    if (ctx->report_count == HD21E_CLIENT_REPORT_DEPTH) {
        return EBUSY;
    }

    h21e_record_t response = {.token = request->token};
    if (request->type == H21E_PPS_STATUS) {
        if (request->length != 0U) {
            return EINVAL;
        }
        hd21e_pps_status_t pps = {0};
        hd21e_pps_get_status(ctx->cfg.pps, &pps);
        response.type       = H21E_PPS_INFO;
        response.length     = 11U;
        response.payload[0] = pps.state;
        response.payload[1] = (uint8_t)pps.time_domain;
        response.payload[2] = (uint8_t)(pps.time_domain >> 8U);
        j232_write_le32(response.payload + 3U, pps.last_second);
        j232_write_le32(response.payload + 7U, pps.pulse_count);
        return report_push(ctx, &response) ? OK : EBUSY;
    }

    status_t result     = apply_pps_control(ctx->cfg.pps, request);
    response.type       = H21E_PPS_RESULT;
    response.length     = 2U;
    response.payload[0] = request->type;
    response.payload[1] = (uint8_t)result;
    return report_push(ctx, &response) ? result : EBUSY;
}

/**
 * @brief 校验紧凑广播正文字节数和保留位，再复制到组发送队列。
 * @param[in,out] ctx 非空 Client 角色状态。
 * @param[in] request 带非零 token 的紧凑广播；正文不携带 MAC 标签。
 * @param[in] now_us 本地微秒，从本次接收起最多排队一秒。
 * @return OK 已入队；EINVAL 线格式无效；EBUSY 组队列已满。
 */
static status_t enqueue_compact(hd21e_client_t *ctx, const h21e_record_t *request, uint64_t now_us)
{
    uint8_t flags        = request->payload[7];
    uint8_t mask         = flags & 7U;
    uint8_t mode         = flags >> 3U;
    unsigned int targets = (mask & 1U) + ((mask >> 1U) & 1U) + ((mask >> 2U) & 1U);
    bool plan            = request->payload[0] == HD21E_COMPACT_PLAN &&
                           ((mode < 2U && request->length == HD21E_PLAN_COMMAND_SIZE &&
                             (mode != 0U || mask == 0U)) ||
                            (mode == 2U && request->length == HD21E_PLAN_UPLOAD_SIZE &&
                             targets == 1U));
    bool record          = request->payload[0] == HD21E_COMPACT_RECORD && (flags & 0xF0U) == 0U &&
                           targets > 0U && request->length == HD21E_RECORD_SIZE;
    status_t status      = EINVAL;
    if (request->token == 0U) {
        return status;
    }
    if (plan || record) {
        status = enqueue_record(ctx, request, HD21E_GROUP_DESTINATION, now_us + HD21E_ROUND_US);
    }
    if (status != OK) {
        h21e_record_t report = {0};
        h21e_make_tx_result(&report, request->token, H21E_SEND_REJECTED);
        (void)report_push(ctx, &report);
    }
    return status;
}

/**
 * @brief 解码通过 UART 帧头、长度和 CRC 校验的记录，再交给对应 Client 控制入口。
 * @param[in,out] ctx 非空角色对象，由 UART 所在任务调用。
 * @param[in] byte 当前串口字节。
 * @param[in] now_us 当前本地单调微秒，供 DATA_TX 等待期限使用。
 * @return 记录受理或拒绝结果；半帧返回 OK，未启动则返回 EAGAIN。
 */
status_t hd21e_client_feed_uart(hd21e_client_t *ctx, uint8_t byte, uint64_t now_us)
{
    if (ctx == NULL) {
        return EINVAL;
    }
    if (!ctx->started) {
        return EAGAIN;
    }

    h21e_record_t request = {0};
    if (!h21e_receive_uart(&ctx->route.uart, byte, &request)) {
        return OK;
    }
    if (request.type >= H21E_PPS_START && request.type <= H21E_PPS_STATUS) {
        return feed_pps_record(ctx, &request);
    }
    if (request.type == H21E_COMPACT_TX) {
        return enqueue_compact(ctx, &request, now_us);
    }
    return feed_data_record(ctx, &request, now_us);
}

/**
 * @brief 标记 UART 接收缺口。
 * @param[in,out] ctx 对象。
 */
void hd21e_client_uart_gap(hd21e_client_t *ctx)
{
    if (ctx != NULL) {
        h21e_uart_gap(&ctx->route.uart);
    }
}

/**
 * @brief 取出待送 UART 的上报。
 * @param[in,out] ctx 对象。
 * @param[out] out 记录。
 * @return OK、EAGAIN 或 EINVAL。
 */
status_t hd21e_client_take_report(hd21e_client_t *ctx, h21e_record_t *out)
{
    if (ctx == NULL || out == NULL) {
        return EINVAL;
    }

    if (ctx->report_count == 0U) {
        return EAGAIN;
    }

    *out             = ctx->reports[ctx->report_head];
    ctx->report_head = (uint8_t)((ctx->report_head + 1U) % HD21E_CLIENT_REPORT_DEPTH);
    --ctx->report_count;
    return OK;
}
