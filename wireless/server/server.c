/**
 * @file server.c
 * @brief 采集侧模组窗口与接收执行逻辑
 * @details 处理 WINDOW_SET、WINDOW_STATE、COMPACT_RX 和连接重组，经 server.h 向 SDK 适配层提供能力。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "server.h"
#include "j232_endian.h"

#include <string.h>

enum {
    WINDOW_MAX_US          = 10000000U,
    ALL_DIRECTIONS         = SERVER_SCAN | SERVER_RX | SERVER_TX,
    WINDOW_ACCEPTED        = 0U,
    WINDOW_OPEN            = 1U,
    WINDOW_ENDED           = 2U,
    WINDOW_REJECTED        = 3U,
    WINDOW_SET_LENGTH      = 13U,
    WINDOW_STATE_LENGTH    = 6U,
    PLAN_IDLE_COMMAND_SIZE = 8U,
    PLAN_UPLOAD_SIZE       = 12U,
    RECORD_BASE_SIZE       = 32U,
    TARGET_MASK            = 7U,
    GROUP_ADDRESS          = 255U,
    COMPACT_PLAN           = 0x11U,
    COMPACT_RECORD         = 0x12U,
    MODE_SHIFT             = 3U,
    MODE_MASK              = 3U,
    MODE_UPLOAD            = 2U
};

/**
 * @brief 按回绕安全的半周期比较判断是否经过期限。
 * @param[in] now 当前单调微秒。
 * @param[in] deadline 与 now 相距小于半周期的时间点。
 * @return 到达或经过期限时为 true。
 */
static bool reached(uint32_t now, uint32_t deadline)
{
    return (uint32_t)(now - deadline) < 0x80000000U;
}

/**
 * @brief 生成统一 WINDOW_STATE 记录。
 * @param[out] report 非空输出。
 * @param[in] token 请求令牌，异步时为零。
 * @param[in] id 被报告的窗口。
 * @param[in] mask 真实就绪能力。
 * @param[in] state 生命周期阶段。
 */
static void report_window(h21e_record_t *report, uint32_t token,
                          uint32_t id, uint8_t mask, uint8_t state)
{
    report->type   = H21E_WINDOW_STATE;
    report->token  = token;
    report->length = WINDOW_STATE_LENGTH;
    j232_write_le32(report->payload, id);
    report->payload[4] = mask;
    report->payload[5] = state;
}

/**
 * @brief READY 或 WAKE 撤销时关闭现有窗口，保留窗口 ID 的单调记录。
 * @param[in,out] server 起始清零，事件泵独占。
 * @param[in] ready WAKE 和 READY 同时有效。
 * @param[out] report 报告存在时写入 WINDOW_STATE。
 * @return 是否产生报告。
 */
bool server_set_ready(h21e_server_t *server, bool ready, h21e_record_t *report)
{
    if (!ready && server->awake) {
        memset(&server->uart, 0, sizeof(server->uart));
    }

    server->awake = ready;
    if (ready || !server->active) {
        return false;
    }

    server->active   = false;
    server->reported = 0U;
    memset(&server->broadcast_assembly, 0, sizeof(server->broadcast_assembly));
    report_window(report, 0U, server->window_id, 0U, WINDOW_ENDED);
    return true;
}

/**
 * @brief 先验证绝对时间差和递增序号，合法请求才可以抢占当前窗口。
 * @param[in,out] server 事件泵独占的状态。
 * @param[in] request MCU 提交的窗口记录。
 * @param[in] now_us 校验通过时的 32 位单调微秒计数。
 * @param[out] report 复制原令牌的 WINDOW_STATE 应答。
 */
void server_set_window(h21e_server_t *server, const h21e_record_t *request,
                       uint32_t now_us, h21e_record_t *report)
{
    uint32_t id = 0U;

    if (request->length >= sizeof(id)) {
        id = j232_read_le32(request->payload);
    }

    report_window(report, request->token, id, 0U, WINDOW_REJECTED);
    if (!server->awake || request->type != H21E_WINDOW_SET || request->token == 0U ||
        request->length != WINDOW_SET_LENGTH || id <= server->window_id) {
        return;
    }

    uint8_t flags        = request->payload[4];
    uint32_t open_after  = j232_read_le32(request->payload + 5);
    uint32_t close_after = j232_read_le32(request->payload + 9);

    if ((flags & ~ALL_DIRECTIONS) != 0U || open_after >= close_after ||
        close_after > WINDOW_MAX_US ||
        (close_after > 1000000U && flags != (SERVER_RX | SERVER_TX))) {
        return;
    }

    server->window_id       = id;
    server->active          = true;
    server->reported        = 0U;
    server->opened_reported = false;
    server->directions      = flags;
    server->opened          = now_us + open_after;
    server->closed          = now_us + close_after;
    report_window(report, request->token, id, 0U, WINDOW_ACCEPTED);
}

/**
 * @brief 先处理关闭边界，再报告开启及变化，从不在截止时刻重开。
 * @param[in,out] server 事件泵独占的状态。
 * @param[in] now_us 当前单调微秒。
 * @param[in] available 扫描及连接当前可用能力位。
 * @param[out] report 有状态变化时产生的异步报告。
 * @return 是否产生报告。
 */
bool server_poll_window(h21e_server_t *server, uint32_t now_us,
                        uint8_t available, h21e_record_t *report)
{
    if (!server->active) {
        return false;
    }

    if (reached(now_us, server->closed)) {
        server->active   = false;
        server->reported = 0U;
        report_window(report, 0U, server->window_id, 0U, WINDOW_ENDED);
        return true;
    }

    if (!reached(now_us, server->opened)) {
        return false;
    }

    uint8_t ready = server->directions & available;

    if (server->opened_reported && ready == server->reported) {
        return false;
    }

    server->reported        = ready;
    server->opened_reported = true;
    report_window(report, 0U, server->window_id, ready, WINDOW_OPEN);
    return true;
}

/**
 * @brief 使用真实能力报告和半开区间共同判断 I/O 权限。
 * @param[in] server 窗口快照。
 * @param[in] now_us 当前单调微秒。
 * @param[in] directions 需要同时开启的方向。
 * @return 方向全部就绪时为 true，事件泵串行调用。
 */
bool server_window_allows(const h21e_server_t *server, uint32_t now_us, uint8_t directions)
{
    return server != NULL && server->awake && server->active && server->opened_reported &&
           (server->reported & directions) == directions &&
           reached(now_us, server->opened) && !reached(now_us, server->closed);
}

/**
 * @brief 确认完整发送可落在半开窗口内，拒绝过期窗口和未知发送预算。
 * @param[in] server 已由 GPIO 和窗口轮询更新的状态。
 * @param[in] tx 当前链路能力。
 * @param[in] request UART 发送请求。
 * @return 本地拒绝、部分提交或全部提交。
 */
h21e_send_outcome_t server_submit_data(const h21e_server_t *server, const h21e_server_tx_t *tx,
                                       const h21e_record_t *request)
{
    if (server == NULL || tx == NULL || request == NULL) {
        return H21E_SEND_REJECTED;
    }
    const uint8_t *payload = request->payload;

    if (request->type != H21E_DATA_TX || request->token == 0U ||
        request->length < H21E_TX_HEADER || tx->node == 0U || tx->node > 3U ||
        payload[6] != tx->node || payload[7] != 0U || tx->sender.submit == NULL ||
        j232_read_le32(payload) != server->window_id) {
        return H21E_SEND_REJECTED;
    }

    if (!server_window_allows(server, tx->now_us, SERVER_TX) || tx->worst_us == 0U ||
        tx->worst_us >= (uint32_t)(server->closed - tx->now_us)) {
        return H21E_SEND_REJECTED;
    }

    return h21e_submit_record(&tx->sender, request);
}

/**
 * @brief 在完整记录校验后再计算窗口基点，拒绝唤醒许可之前的字节。
 * @param[in,out] server 窗口及 UART 状态。
 * @param[in] tx 发送适配和当前时刻。
 * @param[in] byte UART 输入流字节。
 * @param[out] report 应答记录。
 * @return 支持的命令已处理时为 true。
 */
bool server_receive_uart(h21e_server_t *server, const h21e_server_tx_t *tx,
                         uint8_t byte, h21e_record_t *report)
{
    h21e_record_t request = {0};

    if (server == NULL || tx == NULL || report == NULL || !server->awake ||
        !h21e_receive_uart(&server->uart, byte, &request) ||
        request.token == 0U) {
        return false;
    }

    if (request.type == H21E_INSTALL) {
        j232_identity_t id;
        if (!tx->install || request.length != J232_ID_BYTES || !j232_id_unpack(request.payload, &id)) return false;
        if (server->identity.node) {
            if (!j232_id_equal(server->identity, id)) return false;
        } else {
            if (!tx->install(id)) return false;
            server->identity = id;
        }
        *report = request;
        report->type = H21E_INSTALLED;
        return true;
    }
    if (tx->install && !server->identity.node) return false;
    switch (request.type) {
        case H21E_WINDOW_SET:
            server_set_window(server, &request, tx->now_us, report);
            return true;
        case H21E_DATA_TX: {
            h21e_send_outcome_t outcome = server_submit_data(server, tx, &request);

            h21e_make_tx_result(report, request.token, outcome);
            return true;
        }
        default:
            return false;
    }
}

/**
 * @brief 核对紧凑帧类型、保留位、掩码和字段长度。
 * @param[in] data 应用广播数据。
 * @param[in] length 实际字节数。
 * @return 格式有效时为 true，不访问任何密钥。
 */
static bool compact_format_valid(const uint8_t *data, size_t length)
{
    if (data == NULL || length < PLAN_IDLE_COMMAND_SIZE) {
        return false;
    }

    uint8_t flags        = data[7];
    uint8_t mask         = flags & TARGET_MASK;
    unsigned int targets = (mask & 1U) + ((mask >> 1U) & 1U) + ((mask >> 2U) & 1U);

    if (data[0] == COMPACT_PLAN) {
        uint8_t mode = (flags >> MODE_SHIFT) & MODE_MASK;

        if ((flags >> 5U) != 0U || mode > MODE_UPLOAD) {
            return false;
        }

        if (mode == MODE_UPLOAD) {
            return targets == 1U && length == PLAN_UPLOAD_SIZE;
        }

        return length == PLAN_IDLE_COMMAND_SIZE;
    }

    return data[0] == COMPACT_RECORD && (flags >> 4U) == 0U && targets != 0U &&
           length == RECORD_BASE_SIZE;
}

/**
 * @brief 捕获窗口 ID 并透传原始封装，保留 MCU 解析所需的字节序列。
 * @param[in] server 当前窗口。
 * @param[in] now_us 空口收齐时刻。
 * @param[in] data 已通过 SLE 完整性检查及发送方绑定检查的应用数据。
 * @param[in] length 实际数据长度。
 * @param[out] report 通过检查时产生的 UART 异步记录。
 * @return 是否产生报告。必须由采集 MCU 校验业务授权。
 */
bool server_receive_compact(const h21e_server_t *server, uint32_t now_us,
                            const uint8_t *data, size_t length, h21e_record_t *report)
{
    if (report == NULL || !server_window_allows(server, now_us, SERVER_SCAN) ||
        !compact_format_valid(data, length)) {
        return false;
    }

    report->type   = H21E_COMPACT_RX;
    report->token  = 0U;
    report->length = (uint16_t)(4U + length);
    j232_write_le32(report->payload, server->window_id);
    memcpy(report->payload + 4, data, length);
    return true;
}

/**
 * @brief 仅在连接接收窗中处理分段，收齐后由调用方立即排队至 UART。
 * @param[in,out] server 事件泵独占，断链时清零重组槽。
 * @param[in] now_us 空口收齐本段时刻。
 * @param[in] frame 已验证来源的 SSAP 值。
 * @param[in] length SSAP 实际长度。
 * @param[out] report 完整消息对应的 DATA_RX。
 * @return 是否产生 UART 记录。
 */
bool server_receive_value(h21e_server_t *server, uint32_t now_us,
                          const uint8_t *frame, size_t length, h21e_record_t *report)
{
    h21e_segment_t segment = {0};

    if (!server_window_allows(server, now_us, SERVER_RX) ||
        !h21e_decode_segment(frame, length, &segment)) {
        return false;
    }

    return h21e_reassemble(&server->assembly, &segment, now_us, report);
}

/**
 * @brief 扫描许可与连接状态独立，广播分段按组地址进入专用重组槽。
 * @param[in,out] server 窗口和广播收包上下文。
 * @param[in] now_us 分段到达时间。
 * @param[in] frame 已验证物理来源的原始广播数据项。
 * @param[in] length 实际字节数。
 * @param[out] report 收齐后交付给 UART 的记录。
 * @return 重组完整时为 true。
 */
bool server_receive_broadcast(h21e_server_t *server, uint32_t now_us,
                              const uint8_t *frame, size_t length, h21e_record_t *report)
{
    h21e_segment_t segment = {0};

    if (!server_window_allows(server, now_us, SERVER_SCAN) ||
        !h21e_decode_segment(frame, length, &segment) ||
        segment.source != 0U || segment.destination != GROUP_ADDRESS) {
        return false;
    }

    return h21e_reassemble(&server->broadcast_assembly, &segment, now_us, report);
}
