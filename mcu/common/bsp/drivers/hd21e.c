/**
 * @file hd21e.c
 * @brief F407 侧 HD-21E 透传设备驱动
 * @details 设备输入是 DATA_TX 正文字节，驱动补窗口编号并编码为 UART 记录；
 *          输出把 H21E 记录转换为 radio_event_t。所有平台动作经 hd21e_io_t 注入，
 *          主机测试可使用假 UART，F407 板级只需实现回调。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "hd21e.h"
#include "j232_endian.h"

#include <string.h>

enum {
    HD21E_WINDOW_MAX_US    = 10000000U,
    HD21E_PLAN_DURATION_US = 50000U,
    HD21E_WINDOW_RETRY_US  = 50000U,
    HD21E_FIRST_RETRY_US   = 32000U,
    HD21E_OFFER_RETRY_US   = 64000U,
    HD21E_NOTICE_RETRY_US  = 80000U,
    HD21E_NEXT_RETRY_US    = 48000U,
    HD21E_RETRY_GUARD_US   = 6000U,
    HD21E_POLL_BYTES       = 64U,
    HD21E_RECHECK_BATCHES  = 4U, /* 含首次读取最多 320 字节，覆盖最大帧和回执。 */
    HD21E_POLL_INTERVAL_US = 1000U,
    HD21E_READY_TX         = 4U,
    HD21E_PROFILE_ID       = 0x2100U,
    HD21E_NODE_MAX         = 3U
};

/**
 * @brief 从事件队列取出一条上报。
 * @param[in,out] data 驱动数据。
 * @param[in] event 事件。
 * @return 入队成功为 true；队列满时计数丢弃。
 */
static bool push_event(hd21e_data_t *data, const radio_event_t *event)
{
    if (data->event_count == RADIO_EVENT_DEPTH) {
        return false;
    }

    data->events[data->event_tail] = *event;
    data->event_tail               = (uint8_t)((data->event_tail + 1U) % RADIO_EVENT_DEPTH);
    ++data->event_count;
    return true;
}

/**
 * @brief 生成发送完成事件。
 * @param[in,out] data 驱动数据。
 * @param[in] token 发送令牌。
 * @param[in] generation 设备代数。
 * @param[in] status 完成结果。
 * @param[in] now_us 完成时间。
 */
static void emit_tx_result(hd21e_data_t *data, uint32_t token, uint32_t generation,
                           status_t status, uint64_t now_us)
{
    radio_event_t event = {
        .kind          = RADIO_EVENT_TX_DONE,
        .token         = token,
        .generation    = generation,
        .status        = status,
        .ticks         = now_us,
        .stamp_quality = RADIO_STAMP_ESTIMATED};

    (void)push_event(data, &event);
}

/**
 * @brief 结束当前窗口并产生 RX_END 事件。
 * @param[in,out] data 驱动数据。
 * @param[in] status 结束原因。
 * @param[in] now_us 结束时间。
 */
static void close_window(hd21e_data_t *data, status_t status, uint64_t now_us)
{
    if (!data->window_requested) {
        return;
    }

    radio_event_t event = {
        .kind          = RADIO_EVENT_RX_END,
        .token         = data->window_token,
        .generation    = data->generation,
        .status        = status,
        .ticks         = now_us,
        .stamp_quality = RADIO_STAMP_ESTIMATED};

    data->window_requested = false;
    data->window_sent      = false;
    data->window_accepted  = false;
    data->window_active    = false;
    data->window_ready     = 0U;
    (void)push_event(data, &event);
}

/**
 * @brief 清除本次发送状态并产生终态事件。
 * @param[in,out] data 驱动数据。
 * @param[in] status 失败原因。
 * @param[in] now_us 当前时间。
 */
static void abort_tx(hd21e_data_t *data, status_t status, uint64_t now_us)
{
    if (!data->tx_pending) {
        return;
    }

    emit_tx_result(data, data->tx_token, data->tx_generation, status, now_us);
    data->tx_pending = false;
    data->tx_sent    = false;
    if (status != OK) {
        ++data->tx_errors;
    }
}

/**
 * @brief 编码并发送一个 H21E UART 记录。
 * @param[in] config 设备配置。
 * @param[in] record 完整控制记录。
 * @return 串口接受整帧时为 true。
 */
static bool send_record(const hd21e_config_t *config, const h21e_record_t *record)
{
    uint8_t frame[H21E_UART_FRAME_MAX];
    size_t length = h21e_encode_uart(record, frame);

    if (length == 0U) {
        return false;
    }

    return config->io.send(config->io.ctx, frame, length);
}

/**
 * @brief 构造 WINDOW_SET 记录。
 * @param[in] window_id 窗口编号。
 * @param[in] flags 方向位。
 * @param[in] open_after 相对开启时间。
 * @param[in] close_after 相对关闭时间。
 * @param[out] record 控制记录。
 */
static void make_window_record(uint32_t window_id, uint8_t flags,
                               uint32_t open_after, uint32_t close_after,
                               h21e_record_t *record)
{
    *record = (h21e_record_t){
        .type   = H21E_WINDOW_SET,
        .token  = window_id,
        .length = 13U};
    j232_write_le32(record->payload, window_id);
    record->payload[4] = flags;
    j232_write_le32(record->payload + 5U, open_after);
    j232_write_le32(record->payload + 9U, close_after);
}

/**
 * @brief 确认紧凑广播属于当前可扫描窗口，并拒绝迟到的旧窗口报告。
 * @param[in] data 非空的当前窗口状态。
 * @param[in] record 非空通过 UART 校验的 COMPACT_RX 记录。
 * @param[in] now_us 记录校验完成时的单调微秒，窗口终点排除。
 * @return 窗口编号、扫描能力和时刻均匹配时为 true。
 */
static bool compact_in_window(hd21e_data_t *data, const h21e_record_t *record, uint64_t now_us)
{
    hd21e_diag_t *diag = &data->diag;
    if (record->length < 4U) {
        ++diag->scan_short;
    } else if (j232_read_le32(record->payload) != data->window_id) {
        ++diag->scan_changed;
    } else if (now_us >= data->window_end_us) {
        ++diag->scan_late;
        const uint64_t lag = now_us - data->window_end_us;
        if (lag > diag->scan_max_us) diag->scan_max_us = lag > UINT32_MAX ? UINT32_MAX : (uint32_t)lag;
    } else if (now_us < data->window_start_us) {
        ++diag->scan_early;
    } else if (!data->window_requested || !(data->window_ready & HD21E_READY_SCAN)) {
        ++diag->scan_not_ready;
    } else {
        ++diag->scan_ok;
        return true;
    }
    ++diag->compact;
    return false;
}

/**
 * @brief 更新窗口和发送状态，或发布接收事件供上层验证业务。
 * @param[in,out] data 非空驱动数据，由无线主循环独占。
 * @param[in] record 通过串口完整性校验的记录，发布前按值复制。
 * @param[in] now_us 当前单调微秒，迟到的紧凑广播不入队。
 */
static void process_record(hd21e_data_t *data, const h21e_record_t *record, uint64_t now_us)
{
    switch (record->type) {
        case H21E_BOOT:
            if (record->length != 1U || record->payload[0] != 1U) {
                ++data->diag.boot;
                ++data->protocol_errors;
                break;
            }
            if (++data->boot_count == 0U) data->boot_count = 1U;
            data->installed = false;
            data->srv_radio_seen = false;
            data->install_retry = 0U;
            data->boot_seen = true;
            data->link_up   = false;
            data->window_id = 0U;
            abort_tx(data, EIO, now_us);
            close_window(data, ETIME, now_us);
            break;
        case H21E_LINK_STATE:
            if (record->length == 6U && record->payload[0] <= 1U) {
                data->tx_retries_left = 0U; /* 链路变化后不向新连接补发旧任务。 */
                data->link_up = record->payload[0] == 1U;
                data->link_up_count += data->link_up ? 1U : 0U;
            }
            break;
        case H21E_WINDOW_STATE:
            if (record->length == 6U) {
                uint32_t id = (uint32_t)record->payload[0] |
                              ((uint32_t)record->payload[1] << 8U) |
                              ((uint32_t)record->payload[2] << 16U) |
                              ((uint32_t)record->payload[3] << 24U);

                if (id == data->window_id) {
                    switch (record->payload[5]) {
                        case 0U:
                        case 1U:
                            data->window_accepted = true;
                            data->window_ready    = record->payload[4] & data->window_flags;
                            break;
                        case 2U:
                            close_window(data, OK, now_us);
                            break;
                        case 3U:
                            close_window(data, ETIME, now_us);
                            break;
                        default:
                            ++data->diag.window;
                            ++data->protocol_errors;
                            break;
                    }
                }
            } else {
                ++data->diag.window;
                ++data->protocol_errors;
            }
            break;
        case H21E_RADIO_INFO:
            if (h21e_parse_radio_info(record, &data->srv_radio)) {
                data->srv_radio_seen = true;
            } else {
                ++data->diag.info;
                ++data->protocol_errors;
            }
            break;
        case H21E_SCAN_DIAG:
            /* 扫描诊断由外部串口抓包解析，不改变 F407 的窗口状态。 */
            break;
        case H21E_TX_RESULT:
            if (record->length == 2U && data->tx_pending && data->tx_sent &&
                record->token == data->tx_token) {
                ++data->diag.matched;
                const uint64_t elapsed = now_us - data->tx_first_us;
                data->diag.last_matched_token = record->token;
                if (record->token == data->diag.retry_token)
                    data->diag.receipt_elapsed_us = (uint32_t)elapsed;
                if (elapsed > data->diag.peak_us) data->diag.peak_us = (uint32_t)elapsed;
                status_t status = record->payload[0] == 0U ? OK : EIO;

                emit_tx_result(data, data->tx_token, data->tx_generation, status, now_us);
                data->tx_pending = false;
                data->tx_sent    = false;
                if (status != OK) {
                    if (record->payload[1] == H21E_TX_LOCAL) ++data->tx_rejected;
                    else ++data->tx_partial;
                    ++data->tx_errors;
                }
            } else {
                ++data->diag.stray;
                if (record->length == 2U && record->token) {
                    if (record->token == data->diag.miss_token) ++data->diag.late_result;
                    else if (record->token == data->diag.last_matched_token) ++data->diag.duplicate_result;
                }
            }
            break;
        case H21E_DATA_RX:
        case H21E_COMPACT_RX: {
            if (record->length > RADIO_MAX_PAYLOAD) {
                ++data->diag.oversize;
                ++data->protocol_errors;
                break;
            }
            if (record->type == H21E_COMPACT_RX && !compact_in_window(data, record, now_us)) {
                ++data->protocol_errors;
                break;
            }

            radio_event_t event = {
                .kind          = RADIO_EVENT_RX,
                .token         = 0U,
                .generation    = data->generation,
                .status        = OK,
                .ticks         = now_us,
                .stamp_quality = RADIO_STAMP_ESTIMATED,
                .frame_type    = record->type,
                .data_len      = record->length};

            memcpy(event.data, record->payload, record->length);
            (void)push_event(data, &event);
            break;
        }
        case H21E_RX_OVERRUN:
            if (record->length == 8U) {
                ++data->rx_overruns;
            }
            break;
        default:
            ++data->diag.unknown;
            ++data->protocol_errors;
            break;
    }
}

/**
 * @brief 从平台读取并解析可用 UART 字节。
 * @param[in,out] data 驱动数据。
 * @param[in] config 设备配置。
 * @param[in] now_us 当前时间。
 * @note 每轮最多读取固定批量，避免单次轮询长期占用主循环。
 */
static size_t poll_uart(hd21e_data_t *data, const hd21e_config_t *config, uint64_t now_us)
{
    uint8_t bytes[HD21E_POLL_BYTES];
    bool gap     = false;
    size_t count = config->io.read(config->io.ctx, bytes, sizeof(bytes), &gap);

    if (gap) {
        h21e_uart_gap(&data->uart);
    }

    h21e_record_t record = {0};
    for (size_t i = 0U; i < count; ++i) {
        const uint32_t buffered = data->uart.length + 1U;
        const bool received = h21e_receive_uart(&data->uart, bytes[i], &record);
        data->diag.discarded += buffered - data->uart.length -
                                (received ? (uint32_t)H21E_UART_HEADER + record.length + H21E_CRC_SIZE : 0U);
        if (received) {
            const uint32_t errors = data->protocol_errors;
            if (record.type == H21E_INSTALLED) {
                j232_identity_t echoed;
                if (data->boot_seen && data->install_retry && record.token == data->boot_count &&
                    record.length == J232_ID_BYTES && j232_id_unpack(record.payload, &echoed) &&
                    j232_id_equal(echoed, config->identity)) data->installed = true;
                else {
                    ++data->diag.identity;
                    ++data->protocol_errors;
                }
            } else if (data->installed || record.type == H21E_BOOT) {
                process_record(data, &record, now_us);
            }
            if (errors != data->protocol_errors) {
                data->diag.last_type = record.type;
                data->diag.last_length = record.length;
                data->diag.last_value = record.length ? record.payload[0] : 0U;
            }
        }
    }
    return count;
}

/**
 * @brief 初始化设备，复位模组并开始异步接收 BOOT。
 * @param[in,out] dev 设备。
 * @return OK。
 * @note 复位后立即返回，不再阻塞等待 BOOT；BOOT 由后续 hd21e_step() 的
 *       poll_uart() 持续接收并置位 boot_seen。收到 BOOT 前驱动不接受窗口和发送。
 */
static status_t hd21e_init_device(radio_dev_t *dev)
{
    hd21e_data_t *data           = dev->data;
    const hd21e_config_t *config = dev->config;

    memset(data, 0, sizeof(*data));
    data->phy = (radio_phy_t){
        .frequency_hz  = 2400000000U,
        .bitrate_bps   = 1000000U,
        .payload_bytes = H21E_BUSINESS_MAX,
        .profile_id    = HD21E_PROFILE_ID,
        .tx_power_dbm  = 0};

    config->io.reset(config->io.ctx, true);
    /* 1 ms 节拍的首个周期可能不足一毫秒，给 PB10 留出至少 12 ms。 */
    config->io.delay_us(config->io.ctx, 13000U);
    config->io.reset(config->io.ctx, false);
    config->io.delay_us(config->io.ctx, 2000U);

    data->phy_valid = true;
    return OK;
}

/**
 * @brief 查询设备能力。
 * @param[in] dev 设备。
 * @param[out] caps 能力。
 * @return OK 或 EINVAL。
 */
static status_t hd21e_caps(const radio_dev_t *dev, radio_caps_t *caps)
{
    (void)dev;
    if (caps == NULL) {
        return EINVAL;
    }

    *caps = (radio_caps_t){
        .max_payload   = H21E_BUSINESS_MAX,
        .fixed_payload = 0U,
        .features      = RADIO_FEATURE_HALF_DUPLEX | RADIO_FEATURE_BROADCAST |
                         RADIO_FEATURE_TIMED_TX | RADIO_FEATURE_TIMED_RX,
        .turnaround_us = 0U,
        .stamp_hz      = 0U};
    return OK;
}

/**
 * @brief 接受并保存 H21E 名义 PHY。
 * @param[in,out] dev 设备。
 * @param[in] phy 目标 PHY。
 * @return OK 或 EINVAL。
 * @note H21E 工作在固定 UART 和 SLE 连接上，频率字段不参与寄存器配置。
 */
static status_t hd21e_configure(radio_dev_t *dev, const radio_phy_t *phy)
{
    hd21e_data_t *data = dev->data;

    if (phy == NULL || phy->payload_bytes > H21E_TX_HEADER + H21E_BUSINESS_MAX) {
        return EINVAL;
    }

    data->phy       = *phy;
    data->phy_valid = true;
    return OK;
}

/**
 * @brief 返回唯一的 H21E 档位描述。
 * @param[in] dev 设备。
 * @param[in] index 档位序号。
 * @param[out] out 描述。
 * @return OK 或 EAGAIN。
 */
static status_t hd21e_profile_get(const radio_dev_t *dev, uint16_t index,
                                  radio_profile_t *out)
{
    (void)dev;
    if (out == NULL) {
        return EINVAL;
    }

    if (index != 0U) {
        return EAGAIN;
    }

    *out = (radio_profile_t){
        .id              = HD21E_PROFILE_ID,
        .name            = "H21E_SLE",
        .frequency_hz    = 2400000000U,
        .bitrate_bps     = 1000000U,
        .deviation_hz    = 0U,
        .rx_bw_hz        = 0U,
        .packet_bytes    = H21E_BUSINESS_MAX,
        .power_min_dbm   = 0,
        .power_max_dbm   = 0,
        .board_band_mask = 0U};
    return OK;
}

/**
 * @brief 读取当前 PHY。
 * @param[in] dev 设备。
 * @param[out] out PHY。
 * @return OK 或 EAGAIN。
 */
static status_t hd21e_get_phy(const radio_dev_t *dev, radio_phy_t *out)
{
    const hd21e_data_t *data = dev->data;

    if (out == NULL) {
        return EINVAL;
    }

    if (!data->phy_valid) {
        return EAGAIN;
    }

    *out = data->phy;
    return OK;
}

/**
 * @brief 受理一条业务消息并等待窗口打开。
 * @param[in,out] dev 设备。
 * @param[in] request 发送请求，data 为业务消息正文，meta 为传输身份。
 * @return OK、EBUSY、ETIME 或 EINVAL。
 */
static status_t hd21e_submit_tx(radio_dev_t *dev, const radio_tx_req_t *request)
{
    hd21e_data_t *data           = dev->data;
    const hd21e_config_t *config = dev->config;

    if (request == NULL || request->data == NULL ||
        request->len < H21E_BUSINESS_MIN || request->len > H21E_BUSINESS_MAX ||
        request->due.finish_by_us < request->due.not_before_us) {
        return EINVAL;
    }

    if (data->tx_pending) {
        return EBUSY;
    }

    if (request->due.finish_by_us <= config->io.now_us(config->io.ctx)) {
        return ETIME;
    }

    memcpy(data->tx_message, request->data, request->len);
    data->tx_length      = request->len;
    data->tx_token       = request->token;
    data->tx_generation  = request->generation;
    data->tx_due         = request->due;
    data->tx_policy = request->meta.policy;
    data->tx_retries_left = data->tx_policy == RADIO_RETRY_READ ? 2U :
                            (data->tx_policy == RADIO_RETRY_OFFER || data->tx_policy == RADIO_RETRY_NOTICE) ? 1U : 0U;
    data->generation     = request->generation;
    data->tx_session     = request->meta.session != 0U ? request->meta.session : config->session;
    data->tx_source      = request->meta.source != 0U ? request->meta.source : config->identity.node;
    data->tx_destination = request->meta.destination;
    if (request->meta.message_id != 0U) {
        data->tx_message_id      = request->meta.message_id;
        data->tx_next_message_id = data->tx_message_id;
    } else {
        ++data->tx_next_message_id;
        if (data->tx_next_message_id == 0U) {
            ++data->tx_next_message_id;
        }
        data->tx_message_id = data->tx_next_message_id;
    }
    data->tx_pending = true;
    data->tx_sent    = false;
    return OK;
}

/**
 * @brief 受理新窗口并撤销旧窗口，清除旧窗口的方向就绪状态。
 * @param[in,out] dev 已初始化的设备，限无线主循环调用。
 * @param[in] window 半开窗口，本地单调微秒，掩码低三位依次为扫描/接收/发送。
 * @return OK 已受理；ETIME 超出可调度范围；EINVAL 窗口无效。
 */
static status_t hd21e_open_rx(radio_dev_t *dev, const radio_window_t *window)
{
    hd21e_data_t *data           = dev->data;
    const hd21e_config_t *config = dev->config;

    if (window == NULL || window->end_us <= window->start_us) {
        return EINVAL;
    }

    uint64_t now = config->io.now_us(config->io.ctx);

    if (window->end_us <= now || window->end_us - now > HD21E_WINDOW_MAX_US) {
        return ETIME;
    }

    if (data->window_requested) {
        close_window(data, OK, now);
    }

    ++data->window_id;
    if (data->window_id == 0U) {
        ++data->window_id;
    }

    data->window_retried   = false;
    data->window_requested = true;
    data->window_sent      = false;
    data->window_accepted  = false;
    data->window_active    = false;
    data->window_ready     = 0U;
    data->window_token     = window->token;
    data->window_start_us  = window->start_us;
    data->window_end_us    = window->end_us;
    data->window_flags     = window->mask == 0U ? 0x07U : (uint8_t)(window->mask & 0x07U);
    data->generation       = window->generation;
    return OK;
}

/**
 * @brief 设置电源策略。
 * @param[in,out] dev 设备。
 * @param[in] policy 策略。
 * @return OK 或 EINVAL。
 */
static status_t hd21e_set_power_policy(radio_dev_t *dev, const radio_power_policy_t *policy)
{
    hd21e_data_t *data = dev->data;

    if (policy == NULL) {
        return EINVAL;
    }

    data->policy = *policy;
    return OK;
}

/**
 * @brief 记录空闲截止；H21E 的休眠由 WAKE 释放控制。
 * @param[in,out] dev 设备。
 * @param[in] now_us 当前时间。
 * @param[in] next_window_us 下一窗口。
 * @return OK。
 */
static status_t hd21e_idle_until(radio_dev_t *dev, uint64_t now_us, uint64_t next_window_us)
{
    (void)dev;
    (void)now_us;
    (void)next_window_us;
    return OK;
}

/**
 * @brief 输出电源统计。
 * @param[in] dev 设备。
 * @param[out] out 统计。
 */
static void hd21e_get_power_stats(const radio_dev_t *dev, radio_power_stats_t *out)
{
    const hd21e_data_t *data = dev->data;

    if (out == NULL) {
        return;
    }

    memset(out, 0, sizeof(*out));
    out->mode       = data->policy.mode;
    out->wake_count = data->wake_count;
    out->tx_errors  = data->tx_errors;
}

/**
 * @brief 推进设备状态机。
 * @param[in,out] dev 设备。
 * @param[in] now_us 当前时间。
 * @param[in] budget 本次预算。
 * @return 下一次期限。
 */
static uint64_t hd21e_step(radio_dev_t *dev, uint64_t now_us, unsigned budget)
{
    hd21e_data_t *data           = dev->data;
    const hd21e_config_t *config = dev->config;

    (void)budget;
    poll_uart(data, config, now_us);

    /* 到达补发或最终裁决时刻才复查 DMA。前一帧可能将 14 字节回执切在
     * 64 字节批次边界。限制复查次数，持续接收时仍能返回采样任务。 */
    if (data->tx_pending && data->tx_sent &&
        ((data->tx_retries_left && now_us >= data->tx_retry_us) || now_us > data->tx_due.finish_by_us)) {
        const uint32_t matched = data->diag.matched;
        ++data->diag.rechecks;
        for (unsigned i = 0; i < HD21E_RECHECK_BATCHES && data->tx_pending; ++i) {
            const uint64_t current = config->io.now_us(config->io.ctx);
            if (current > now_us) now_us = current;
            if (poll_uart(data, config, now_us) < HD21E_POLL_BYTES) break;
        }
        if (data->diag.matched != matched) ++data->diag.recheck_hits;
        const uint64_t current = config->io.now_us(config->io.ctx);
        if (current > now_us) now_us = current;
    }

    /* 模组重启也要重发。身份确认前不交付业务窗口，重试不依赖 PPS。 */
    if (data->boot_seen && !data->installed) {
        if (!data->wake_high) {
            config->io.wake(config->io.ctx, true);
            data->wake_high = true;
            ++data->wake_count;
        }
        if (now_us >= data->install_retry && config->io.ready(config->io.ctx)) {
            h21e_record_t request = {.type = H21E_INSTALL, .length = J232_ID_BYTES, .token = data->boot_count};
            j232_id_pack(request.payload, config->identity);
            if (send_record(config, &request)) data->install_retry = now_us + 200000U;
        }
        if (data->window_requested && now_us >= data->window_end_us) close_window(data, ETIME, now_us);
        return now_us + HD21E_POLL_INTERVAL_US;
    }

    if (data->window_requested) {
        if (now_us >= data->window_end_us) {
            status_t status = data->window_active ? OK : ETIME;

            if (data->wake_high) {
                config->io.wake(config->io.ctx, false);
                data->wake_high = false;
            }
            close_window(data, status, now_us);
        } else {
            if (!data->wake_high) {
                config->io.wake(config->io.ctx, true);
                data->wake_high = true;
                ++data->wake_count;
            }

            /* 仅重试窗口控制帧。Server 要求编号递增，迟到的旧确认不能打开新窗。 */
            if (data->window_sent && !data->window_accepted && !data->window_retried &&
                now_us >= data->window_retry_us && data->window_end_us - now_us > HD21E_WINDOW_RETRY_US) {
                ++data->window_id;
                data->window_retried = true;
                data->window_sent    = false;
            }
            if (!data->window_sent && data->boot_seen &&
                config->io.ready(config->io.ctx)) {
                uint64_t start       = data->window_start_us > now_us ? data->window_start_us : now_us;
                uint32_t open_after  = (uint32_t)(start - now_us);
                uint32_t close_after = (uint32_t)(data->window_end_us - now_us);

                /* Server 在收到完整 WINDOW_SET 后才开始计时。仅接收的扫描窗提前停扫，
                 * 给最后一帧的 UART 回传留时间，MCU 仍按原窗口号及本地截止时刻验收。 */
                const bool scan_rx = (data->window_flags & (HD21E_READY_SCAN | HD21E_READY_TX)) == HD21E_READY_SCAN &&
                                     data->window_end_us - data->window_start_us <= HD21E_PLAN_DURATION_US;
                const uint32_t drain = scan_rx ? config->scan_drain_us : 0U;
                if (close_after <= HD21E_WINDOW_MAX_US && close_after > open_after &&
                    close_after - open_after > drain) {
                    h21e_record_t record = {0};

                    if (scan_rx) open_after = open_after > config->scan_lead_us ? open_after - config->scan_lead_us : 0U;
                    make_window_record(data->window_id, data->window_flags,
                                       open_after, close_after - drain, &record);
                    if (send_record(config, &record)) {
                        data->window_sent     = true;
                        data->window_retry_us = now_us + HD21E_WINDOW_RETRY_US;
                    }
                }
            }

            if (data->window_sent && data->window_accepted && now_us >= data->window_start_us) {
                data->window_active = true;
            }
        }
    }

    if (data->tx_pending) {
        const bool retry = data->tx_sent && data->tx_retries_left && now_us >= data->tx_retry_us &&
                           data->window_id == data->tx_first_window &&
                           now_us + HD21E_RETRY_GUARD_US <= data->tx_due.finish_by_us &&
                           now_us + HD21E_RETRY_GUARD_US < data->window_end_us;
        if (now_us > data->tx_due.finish_by_us) {
            if (data->tx_sent) {
                ++data->tx_no_result;
                if (data->tx_policy == RADIO_RETRY_READ) ++data->diag.read_miss;
                else {
                    ++data->diag.other_miss;
                    if (data->tx_policy == RADIO_RETRY_NOTICE) ++data->diag.notice_miss;
                    if (data->tx_policy == RADIO_RETRY_OFFER) ++data->diag.query_miss;
                }
                data->diag.miss_length = data->tx_length;
                data->diag.miss_opcode = data->tx_length > 1U ? data->tx_message[1] : 0U;
                data->diag.miss_token = data->tx_token;
                data->diag.miss_margin = data->tx_margin;
                if (data->window_id != data->tx_first_window) ++data->diag.miss_changed;
            } else ++data->tx_not_sent;
            abort_tx(data, ETIME, now_us);
        } else if ((!data->tx_sent || retry) && data->window_active && data->window_sent &&
                   (data->window_ready & HD21E_READY_TX) != 0U &&
                   now_us >= data->tx_due.not_before_us && config->io.ready(config->io.ctx)) {
            h21e_record_t record = {
                .type   = H21E_DATA_TX,
                .token  = data->tx_token,
                .length = (uint16_t)(H21E_TX_HEADER + data->tx_length)};

            j232_write_le32(record.payload, data->window_id);
            record.payload[4]  = (uint8_t)data->tx_session;
            record.payload[5]  = (uint8_t)(data->tx_session >> 8U);
            record.payload[6]  = data->tx_source;
            record.payload[7]  = data->tx_destination;
            record.payload[8]  = (uint8_t)data->tx_message_id;
            record.payload[9]  = (uint8_t)(data->tx_message_id >> 8U);
            record.payload[10] = (uint8_t)data->tx_length;
            record.payload[11] = (uint8_t)(data->tx_length >> 8U);
            memcpy(record.payload + H21E_TX_HEADER, data->tx_message, data->tx_length);
            if (send_record(config, &record)) {
                /* 同一令牌、消息号、窗口及内容，任意一次匹配回执即结束。 */
                if (data->tx_sent) {
                    --data->tx_retries_left;
                    ++data->diag.send_retries;
                    data->diag.retry_token = data->tx_token;
                    data->diag.retry_elapsed_us = (uint32_t)(now_us - data->tx_first_us);
                    data->diag.receipt_elapsed_us = 0U;
                    if (data->tx_policy == RADIO_RETRY_OFFER) ++data->diag.offer_retries;
                    if (data->tx_policy == RADIO_RETRY_NOTICE) ++data->diag.notice_retries;
                    data->tx_retry_us = now_us + HD21E_NEXT_RETRY_US;
                } else {
                    if (data->tx_policy == RADIO_RETRY_READ) ++data->diag.first_read;
                    else ++data->diag.first_other;
                    if (data->tx_policy == RADIO_RETRY_NOTICE) ++data->diag.notices;
                    data->tx_first_us = now_us;
                    data->tx_margin = (uint32_t)(data->window_end_us - now_us);
                    data->tx_first_window = data->window_id;
                    uint32_t delay = HD21E_FIRST_RETRY_US;
                    if (data->tx_policy == RADIO_RETRY_OFFER) delay = HD21E_OFFER_RETRY_US;
                    if (data->tx_policy == RADIO_RETRY_NOTICE) delay = HD21E_NOTICE_RETRY_US;
                    data->tx_retry_us = now_us + delay;
                    data->tx_sent = true;
                }
            }
        }
    }

    if (!data->window_requested && data->wake_high) {
        config->io.wake(config->io.ctx, false);
        data->wake_high = false;
    }

    uint64_t deadline = now_us + HD21E_POLL_INTERVAL_US;

    if (data->window_requested) {
        if (data->window_active) {
            deadline = data->window_end_us;
        } else if (!data->window_sent && data->window_start_us > now_us) {
            deadline = data->window_start_us;
        }
    }

    if (data->tx_pending && data->tx_due.finish_by_us < deadline) {
        deadline = data->tx_due.finish_by_us;
    }
    if (data->tx_pending && data->tx_sent && data->tx_retries_left &&
        data->window_active && data->window_id == data->tx_first_window) {
        const uint64_t next = data->tx_retry_us > now_us ? data->tx_retry_us : now_us + HD21E_POLL_INTERVAL_US;
        if (next < deadline) deadline = next;
    }

    return deadline;
}

/**
 * @brief 取出一条事件。
 * @param[in,out] dev 设备。
 * @param[out] out 事件。
 * @return OK 或 EAGAIN/EINVAL。
 */
static status_t hd21e_take_event(radio_dev_t *dev, radio_event_t *out)
{
    hd21e_data_t *data = dev->data;

    if (out == NULL) {
        return EINVAL;
    }

    if (data->event_count == 0U) {
        return EAGAIN;
    }

    *out             = data->events[data->event_head];
    data->event_head = (uint8_t)((data->event_head + 1U) % RADIO_EVENT_DEPTH);
    --data->event_count;
    return OK;
}

/**
 * @brief 停止设备，释放窗口和发送状态。
 * @param[in,out] dev 设备。
 * @param[in] deadline_us 停止期限。
 * @return OK。
 */
static status_t hd21e_stop(radio_dev_t *dev, uint64_t deadline_us)
{
    hd21e_data_t *data           = dev->data;
    const hd21e_config_t *config = dev->config;

    (void)deadline_us;
    abort_tx(data, ETIME, config->io.now_us(config->io.ctx));
    close_window(data, OK, config->io.now_us(config->io.ctx));

    if (data->wake_high) {
        config->io.wake(config->io.ctx, false);
        data->wake_high = false;
    }

    return OK;
}

/** @brief 驱动操作表。 */
static const radio_ops_t s_hd21e_ops = {
    .init             = hd21e_init_device,
    .caps             = hd21e_caps,
    .configure        = hd21e_configure,
    .profile_get      = hd21e_profile_get,
    .get_phy          = hd21e_get_phy,
    .submit_tx        = hd21e_submit_tx,
    .open_rx          = hd21e_open_rx,
    .set_power_policy = hd21e_set_power_policy,
    .idle_until       = hd21e_idle_until,
    .get_power_stats  = hd21e_get_power_stats,
    .step             = hd21e_step,
    .take_event       = hd21e_take_event,
    .stop             = hd21e_stop};

/**
 * @brief 绑定 H21E 设备实例。
 * @param[in,out] dev 设备。
 * @param[in] config 配置。
 * @param[in,out] data 运行数据。
 * @return OK 或 EINVAL。
 */
status_t hd21e_bind(radio_dev_t *dev, const hd21e_config_t *config, hd21e_data_t *data)
{
    if (dev == NULL || config == NULL || data == NULL ||
        !config->identity.group || !config->identity.device || config->identity.node < 1U || config->identity.node > HD21E_NODE_MAX ||
        config->session == 0U ||
        config->io.send == NULL || config->io.read == NULL ||
        config->io.wake == NULL || config->io.ready == NULL ||
        config->io.reset == NULL || config->io.now_us == NULL ||
        config->io.delay_us == NULL) {
        return EINVAL;
    }

    if (dev->name == NULL) {
        dev->name = "h21e";
    }

    dev->config = config;
    dev->data   = data;
    dev->api    = &s_hd21e_ops;
    dev->ready  = false;
    return OK;
}
