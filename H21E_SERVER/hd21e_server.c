/**
 * @file hd21e_server.c
 * @brief HD-21E Server 角色状态机、队列与透传实现
 * @details 复用 server.c 的窗口和重组控制面，在其上补充平台回调、WAKE/READY
 *          状态、上报队列与待提交发送队列。SDK 和 GPIO 的访问全部经回调注入。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版，按 H21E 分册第 9 节建立。
 */
#include "hd21e_server.h"

#include "h21e_wire.h"

#include <string.h>

/**
 * @brief 向 MCU 上报队列压入一条完整记录。
 * @param[in,out] ctx 角色对象。
 * @param[in] report 非空记录，内容在返回前复制。
 * @return 入队成功时为 true；队列满时丢弃新上报并累计丢弃数。
 * @note 不覆盖尚未被 UART 取走的旧记录，避免协议状态被静默替换。
 */
static bool report_push(hd21e_server_t *ctx, const h21e_record_t *report)
{
    if (ctx->report_count == HD21E_SERVER_REPORT_DEPTH) {
        ++ctx->reports_dropped;
        return false;
    }

    ctx->reports[ctx->report_tail] = *report;
    ctx->report_tail = (uint8_t)((ctx->report_tail + 1U) % HD21E_SERVER_REPORT_DEPTH);
    ++ctx->report_count;
    return true;
}

/**
 * @brief 从 MCU 上报队列取出最旧记录。
 * @param[in,out] ctx 角色对象。
 * @param[out] out 记录副本。
 * @return 成功为 OK，空为 EAGAIN。
 */
static status_t report_pop(hd21e_server_t *ctx, h21e_record_t *out)
{
    if (ctx->report_count == 0U) {
        return EAGAIN;
    }

    *out = ctx->reports[ctx->report_head];
    ctx->report_head = (uint8_t)((ctx->report_head + 1U) % HD21E_SERVER_REPORT_DEPTH);
    --ctx->report_count;
    return OK;
}

/**
 * @brief 写一个小端 32 位字段。
 * @param[out] dst 至少四字节目标。
 * @param[in] value 字段值。
 */
static void write_le32(uint8_t *dst, uint32_t value)
{
    for (unsigned int i = 0U; i < 4U; ++i) {
        dst[i] = (uint8_t)(value >> (i * 8U));
    }
}

/**
 * @brief 把 WINDOW_SET 编码为控制面接受的数据记录。
 * @param[in] window 窗口请求。
 * @param[in] token 原请求令牌或窗口编号。
 * @param[out] record 完整控制记录。
 * @return 参数合法时为 true。
 * @note 控制面只检查方向和期限；本函数不访问硬件。
 */
static bool make_window_record(const hd21e_window_t *window, uint32_t token,
                               h21e_record_t *record)
{
    if (window == NULL || token == 0U || window->id == 0U ||
        window->open_after_us >= window->close_after_us ||
        (window->flags & (uint8_t)~7U) != 0U) {
        return false;
    }

    *record = (h21e_record_t) {
        .type = H21E_WINDOW_SET,
        .token = token,
        .length = 13U
    };
    write_le32(record->payload, window->id);
    record->payload[4] = window->flags;
    write_le32(record->payload + 5U, window->open_after_us);
    write_le32(record->payload + 9U, window->close_after_us);
    return true;
}

/**
 * @brief 把一条 DATA_TX 构造为 MCU 请求记录。
 * @param[in] ctx 角色对象，用于取得当前窗口编号和节点地址。
 * @param[in] msg 业务消息。
 * @param[in] token 原请求令牌。
 * @param[out] record 完整 DATA_TX 记录。
 * @return 参数及长度合法时为 true。
 * @note 服务器只接受当前窗口编号；调用前必须已通过 WINDOW_SET 建立窗口。
 */
static bool make_data_tx(const hd21e_server_t *ctx, const hd21e_msg_t *msg,
                         uint32_t token, h21e_record_t *record)
{
    if (ctx == NULL || msg == NULL || token == 0U ||
        msg->data == NULL || msg->length == 0U ||
        msg->length > H21E_BUSINESS_MAX) {
        return false;
    }

    record->type = H21E_DATA_TX;
    record->token = token;
    record->length = (uint16_t)(H21E_TX_HEADER + msg->length);
    write_le32(record->payload, ctx->core.window_id);
    record->payload[4] = (uint8_t)msg->session;
    record->payload[5] = (uint8_t)(msg->session >> 8U);
    record->payload[6] = msg->source;
    record->payload[7] = msg->destination;
    record->payload[8] = (uint8_t)msg->message_id;
    record->payload[9] = (uint8_t)(msg->message_id >> 8U);
    record->payload[10] = (uint8_t)msg->length;
    record->payload[11] = (uint8_t)(msg->length >> 8U);
    memcpy(record->payload + H21E_TX_HEADER, msg->data, msg->length);
    return true;
}

/**
 * @brief 将当前 WAKE 电平同步到 READY 和窗口控制面。
 * @param[in,out] ctx 角色对象。
 * @param[in] now_us 当前本地时间。
 * @note 仅在电平发生变化时驱动 READY，避免重复写 GPIO；窗口结束报告由
 *       server_set_ready() 生成并排队。
 */
static void sync_wake(hd21e_server_t *ctx, uint64_t now_us)
{
    bool wake = ctx->cfg.wake_level(ctx->cfg.ctx);
    bool report_wake = (bool)ctx->core.awake;

    if (wake == report_wake && !ctx->wake_event) {
        return;
    }

    ctx->wake_event = false;
    ctx->cfg.set_ready(ctx->cfg.ctx, wake);

    h21e_record_t report;

    if (server_set_ready(&ctx->core, wake, &report)) {
        (void)report_push(ctx, &report);
    }

    (void)now_us;
}

/**
 * @brief 向平台取一条当前连接发送能力并提交队首发送项。
 * @param[in,out] ctx 角色对象。
 * @param[in] now_us 当前本地时间。
 * @param[in] budget 本次最多处理的发送项数。
 * @return 处理成功或队列为空时为 true，队首仍因窗口未开而等待时为 false。
 * @note 一项被接受或本地拒绝都会产生一条 TX_RESULT；队列满时保留待发项，
 *       等待 UART 获取上报空间后再继续。
 */
static bool drain_tx(hd21e_server_t *ctx, uint64_t now_us, unsigned budget)
{
    for (unsigned int processed = 0U; processed < budget && ctx->tx_count != 0U; ++processed) {
        if (now_us > ctx->tx[ctx->tx_head].deadline_us) {
            h21e_record_t report;

            h21e_make_tx_result(&report, ctx->tx[ctx->tx_head].record.token,
                                H21E_SEND_REJECTED);
            (void)report_push(ctx, &report);
            ++ctx->tx_rejected;
            ctx->tx_head = (uint8_t)((ctx->tx_head + 1U) % HD21E_SERVER_TX_DEPTH);
            --ctx->tx_count;
            continue;
        }

        h21e_server_tx_t tx = ctx->cfg.link(ctx->cfg.ctx, (uint32_t)now_us);

        if (!server_window_allows(&ctx->core, (uint32_t)now_us, SERVER_TX)) {
            return false;
        }

        if (tx.sender.submit == NULL) {
            h21e_record_t report;

            h21e_make_tx_result(&report, ctx->tx[ctx->tx_head].record.token,
                                H21E_SEND_REJECTED);
            (void)report_push(ctx, &report);
            ++ctx->tx_rejected;
            ctx->tx_head = (uint8_t)((ctx->tx_head + 1U) % HD21E_SERVER_TX_DEPTH);
            --ctx->tx_count;
            continue;
        }

        h21e_send_outcome_t outcome = server_submit_data(&ctx->core, &tx,
                                                         &ctx->tx[ctx->tx_head].record);
        h21e_record_t report;

        h21e_make_tx_result(&report, ctx->tx[ctx->tx_head].record.token, outcome);

        if (outcome == H21E_SEND_REJECTED) {
            ++ctx->tx_rejected;
        } else {
            ++ctx->tx_sent;
        }

        (void)report_push(ctx, &report);
        ctx->tx_head = (uint8_t)((ctx->tx_head + 1U) % HD21E_SERVER_TX_DEPTH);
        --ctx->tx_count;
    }

    return ctx->tx_count == 0U;
}

/**
 * @brief 绑定平台回调并初始化角色对象。
 * @param[out] ctx 目标对象。
 * @param[in] cfg 回调表。
 * @return OK 或 EINVAL。
 */
status_t hd21e_server_init(hd21e_server_t *ctx, const hd21e_server_cfg_t *cfg)
{
    if (ctx == NULL || cfg == NULL || cfg->link == NULL || cfg->available == NULL ||
        cfg->wake_level == NULL || cfg->set_ready == NULL) {
        return EINVAL;
    }

    memset(ctx, 0, sizeof(*ctx));
    ctx->cfg = *cfg;
    return OK;
}

/**
 * @brief 标记角色进入运行状态。
 * @param[in,out] ctx 对象。
 * @return OK 或 EINVAL。
 * @note 不主动复位模组或注册 SDK 回调；这些由平台适配层在启动前完成。
 */
status_t hd21e_server_start(hd21e_server_t *ctx)
{
    if (ctx == NULL || ctx->cfg.wake_level == NULL) {
        return EINVAL;
    }

    ctx->started = true;
    return OK;
}

/**
 * @brief 记录 WAKE 引脚变化并唤醒任务处理。
 * @param[in,out] ctx 对象。
 * @param[in] asserted WAKE 是否为高。
 */
void hd21e_server_on_wake_isr(hd21e_server_t *ctx, bool asserted)
{
    if (ctx != NULL && asserted) {
        ctx->wake_event = true;
    }
}

/**
 * @brief 直接接受一条窗口请求。
 * @param[in,out] ctx 对象。
 * @param[in] window 窗口描述。
 * @param[in] received_us 收到请求时的本地时间。
 * @return OK、EINVAL 或 EAGAIN。
 * @note 成功时只排队应答，不立即改变 SDK 扫描状态。
 */
status_t hd21e_server_set_window(hd21e_server_t *ctx, const hd21e_window_t *window,
                                 uint64_t received_us)
{
    if (ctx == NULL || window == NULL) {
        return EINVAL;
    }

    if (!ctx->core.awake) {
        return EAGAIN;
    }

    h21e_record_t request;
    h21e_record_t report;

    if (!make_window_record(window, window->id, &request)) {
        return EINVAL;
    }

    server_set_window(&ctx->core, &request, (uint32_t)received_us, &report);

    if (report.payload[5] != 0U) {
        return EINVAL;
    }

    (void)report_push(ctx, &report);
    return OK;
}

/**
 * @brief 请求平台开启被动扫描。
 * @param[in,out] ctx 对象。
 * @param[in] deadline_us 最晚本地时间。
 * @return OK、EUNSUP 或 EBUSY。
 */
status_t hd21e_server_open_scan(hd21e_server_t *ctx, uint64_t deadline_us)
{
    if (ctx == NULL) {
        return EINVAL;
    }

    if (ctx->cfg.scan == NULL) {
        return EUNSUP;
    }

    if (ctx->core.active) {
        return EBUSY;
    }

    return ctx->cfg.scan(ctx->cfg.ctx, true, deadline_us) ? OK : EBUSY;
}

/**
 * @brief 把一条完整业务消息排队到发送路径。
 * @param[in,out] ctx 对象。
 * @param[in] msg 业务消息。
 * @param[in] token 原请求令牌。
 * @param[in] deadline_us 最晚提交给 SDK 的时间。
 * @return OK、EINVAL 或 EBUSY。
 */
status_t hd21e_server_send(hd21e_server_t *ctx, const hd21e_msg_t *msg,
                           uint32_t token, uint64_t deadline_us)
{
    if (ctx == NULL || msg == NULL) {
        return EINVAL;
    }

    if (ctx->tx_count == HD21E_SERVER_TX_DEPTH) {
        return EBUSY;
    }

    hd21e_msg_t saved = *msg;
    uint8_t copy[H21E_BUSINESS_MAX];

    if (saved.length > sizeof(copy) || saved.data == NULL || saved.length == 0U) {
        return EINVAL;
    }

    memcpy(copy, saved.data, saved.length);
    saved.data = copy;

    h21e_record_t record;

    if (!make_data_tx(ctx, &saved, token, &record)) {
        return EINVAL;
    }

    ctx->tx[ctx->tx_tail].record = record;
    ctx->tx[ctx->tx_tail].deadline_us = deadline_us;
    ctx->tx_tail = (uint8_t)((ctx->tx_tail + 1U) % HD21E_SERVER_TX_DEPTH);
    ++ctx->tx_count;
    ++ctx->tx_queued;
    return OK;
}

/**
 * @brief 处理 SDK 推送的扫描或连接接收数据。
 * @param[in,out] ctx 对象。
 * @param[in] rx 接收事件副本。
 * @return OK、EAGAIN 或 EINVAL。
 * @note 连接接收必须已具备 SERVER_RX 窗口；扫描必须已具备 SERVER_SCAN 窗口。
 */
status_t hd21e_server_push_rx(hd21e_server_t *ctx, const hd21e_rx_t *rx)
{
    if (ctx == NULL || rx == NULL || rx->data == NULL || rx->length == 0U) {
        return EINVAL;
    }

    h21e_record_t report;

    if (rx->source == HD21E_RX_SSAP) {
        if (rx->generation != 0U && rx->generation < ctx->generation) {
            return EAGAIN;
        }

        if (rx->generation > ctx->generation) {
            ctx->generation = rx->generation;
        }

        if (server_receive_value(&ctx->core, (uint32_t)rx->now_us, rx->data,
                                 rx->length, &report)) {
            ++ctx->rx_messages;
            (void)report_push(ctx, &report);
            return OK;
        }

        return EAGAIN;
    }

    if (server_receive_compact(&ctx->core, (uint32_t)rx->now_us, rx->data,
                               rx->length, &report)) {
        (void)report_push(ctx, &report);
        return OK;
    }

    if (server_receive_broadcast(&ctx->core, (uint32_t)rx->now_us, rx->data,
                                 rx->length, &report)) {
        ++ctx->rx_messages;
        (void)report_push(ctx, &report);
        return OK;
    }

    return EAGAIN;
}

/**
 * @brief 根据角色事务状态判断是否可由运行任务申请芯片休眠。
 * @param[in,out] ctx 任务独占的 Server 状态。
 * @param[in] now_us 保留的本地时间参数。
 * @return WAKE 为低且事务排空时返回 OK，仍有工作时返回 EBUSY。
 * @note UART 硬件排空、最后一次 WAKE 检查及 SDK 否决票由运行任务处理。
 */
status_t hd21e_server_try_sleep(hd21e_server_t *ctx, uint64_t now_us)
{
    if (ctx == NULL) {
        return EINVAL;
    }

    if (ctx->cfg.wake_level(ctx->cfg.ctx) || ctx->wake_event || ctx->core.awake ||
        ctx->tx_count != 0U || ctx->report_count != 0U || ctx->core.active) {
        return EBUSY;
    }

    uint8_t available = ctx->cfg.available(ctx->cfg.ctx);

    if ((available & SERVER_SCAN) != 0U) {
        return EBUSY;
    }

    (void)now_us;
    return OK;
}

/**
 * @brief 推进 WAKE/READY、窗口、上报和发送队列。
 * @param[in,out] ctx 对象。
 * @param[in] now_us 当前本地时间。
 * @param[in] budget 本次预算。
 * @return 下一次需要调用的期限。
 */
uint64_t hd21e_server_step(hd21e_server_t *ctx, uint64_t now_us, unsigned budget)
{
    if (ctx == NULL || !ctx->started || budget == 0U) {
        return UINT64_MAX;
    }

    sync_wake(ctx, now_us);

    uint8_t available = ctx->cfg.available(ctx->cfg.ctx);
    h21e_record_t report;

    ctx->available = available;

    if (server_poll_window(&ctx->core, (uint32_t)now_us, available, &report)) {
        (void)report_push(ctx, &report);
    }

    if (ctx->cfg.radio_step != NULL &&
        ctx->cfg.radio_step(ctx->cfg.ctx, &ctx->core, &report)) {
        (void)report_push(ctx, &report);
    }

    (void)drain_tx(ctx, now_us, budget);

    if (ctx->tx_count != 0U) {
        return ctx->tx[ctx->tx_head].deadline_us;
    }

    if (ctx->core.active) {
        uint32_t now32 = (uint32_t)now_us;
        uint32_t remaining = ctx->core.closed - now32;

        return remaining < 0x80000000U ? now_us + remaining : now_us + 1000U;
    }

    return UINT64_MAX;
}

/**
 * @brief 读取状态快照。
 * @param[in] ctx 对象。
 * @param[out] out 状态。
 */
void hd21e_server_get_status(const hd21e_server_t *ctx, hd21e_server_status_t *out)
{
    if (ctx == NULL || out == NULL) {
        return;
    }

    out->state = ctx->core.awake ? (ctx->core.active ? HD21E_STATE_READY :
                                                    HD21E_STATE_IDLE) :
                                  (ctx->core.window_id == 0U ? HD21E_STATE_BOOT :
                                                                HD21E_STATE_SLEEP);
    out->generation = ctx->generation;
    out->window_id = ctx->core.window_id;
    out->directions = ctx->core.directions;
    out->available = ctx->available;
    out->ready = ctx->core.awake;
    out->wake = ctx->cfg.wake_level(ctx->cfg.ctx);
    out->window_active = ctx->core.active;
    out->tx_pending = ctx->tx_count;
    out->reports_queued = ctx->report_count;
    out->tx_sent = ctx->tx_sent;
    out->tx_rejected = ctx->tx_rejected;
    out->reports_dropped = ctx->reports_dropped;
}

/**
 * @brief 解析 MCU UART 字节并处理完整记录。
 * @param[in,out] ctx 对象。
 * @param[in] byte 输入字节。
 * @param[in] now_us 记录处理时刻。
 * @return OK、EAGAIN 或 EINVAL。
 */
status_t hd21e_server_feed_uart(hd21e_server_t *ctx, uint8_t byte, uint64_t now_us)
{
    if (ctx == NULL) {
        return EINVAL;
    }

    if (!ctx->started) {
        return EAGAIN;
    }

    if (!ctx->core.awake) {
        return EAGAIN;
    }

    h21e_server_tx_t tx = ctx->cfg.link(ctx->cfg.ctx, (uint32_t)now_us);
    h21e_record_t report;

    if (server_receive_uart(&ctx->core, &tx, byte, &report)) {
        (void)report_push(ctx, &report);
        return OK;
    }

    return OK;
}

/**
 * @brief 通知解析器当前字节流出现缺口。
 * @param[in,out] ctx 对象。
 * @note 只丢弃半帧，保留窗口和连接状态；后续字节仍可从下一个分隔符恢复。
 */
void hd21e_server_uart_gap(hd21e_server_t *ctx)
{
    if (ctx != NULL) {
        h21e_uart_gap(&ctx->core.uart);
    }
}

/**
 * @brief 取出待送入 UART 的一条完整上报。
 * @param[in,out] ctx 对象。
 * @param[out] out 记录。
 * @return OK、EAGAIN 或 EINVAL。
 */
status_t hd21e_server_take_report(hd21e_server_t *ctx, h21e_record_t *out)
{
    if (ctx == NULL || out == NULL) {
        return EINVAL;
    }

    return report_pop(ctx, out);
}
