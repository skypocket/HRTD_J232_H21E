/**
 * @file client_radio.c
 * @brief Client SLE 三路绑定与 SSAP 发现
 * @details 使用安装地址筛选广告，按连接完成配对、MTU 协商、属性发现及订阅。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "client_radio.h"
#include "client_install.h"
#include "j232_endian.h"
#include "nv.h"
#include "hal_reboot.h"
#include "client_sdk.h"
#include "h21e_fw_service.h"
#include "h21e_sdk_phy.h"
#include "sle_connection_manager.h"
#include "sle_device_discovery.h"
#include "sle_device_manager.h"
#include "sle_ssap_client.h"
#include "tcxo.h"

#include <string.h>

enum {
    DISCOVERY_INTERVAL = 160U,
    DISCOVERY_WINDOW   = 40U,
    NO_NODE            = CLIENT_NODE_COUNT
};
enum {
    COMPACT_ADV_ID        = 1U,
    COMPACT_ADV_US        = 20000U,
    COMPACT_STOP_GUARD_US = 5000U
};

typedef struct {
    client_sdk_peer_t sdk; /**< 角色任务拥有的 SDK 连接和属性。 */
    uint32_t generation;   /**< 同一安装节点每次重新连接递增。 */
    uint16_t maximum;      /**< 保守扣除 SSAP 开销后的值长度。 */
    bool connected;        /**< 已找到对应物理连接，可能仍在等待配对。 */
} client_radio_peer_t;

/** @brief 只接收本组设备。SDK 连接事件还须命中本次扫描选定的完整地址。 */
static sle_addr_t s_addresses[CLIENT_NODE_COUNT];
static sle_addr_t s_hub = {.type = SLE_ADDRESS_TYPE_PUBLIC};
static uint16_t s_group;
static uint64_t s_reboot_at;

static client_radio_peer_t s_peers[CLIENT_NODE_COUNT]; /**< 应用任务独占。 */
static uint8_t s_client_id;                            /**< SDK SSAP 客户端实例。 */
static uint8_t s_connecting = NO_NODE;                 /**< 等待停止扫描或连接完成的节点。 */
static bool s_seeking;                                 /**< SDK 扫描已受理。 */
static client_radio_diag_t s_diag;                     /**< SLE 诊断累计快照。 */
static uint64_t s_compact_stop_us;                     /**< TCXO 停止期限，零表示无已提交广播。 */
static volatile uint32_t s_compact_deadline_us;        /**< 当前广播子窗截止时刻低 32 位。 */
static volatile uint32_t s_compact_started;            /**< SDK 启动回调次数。 */
static volatile uint32_t s_compact_event_rc;           /**< SDK 最近启动回调状态。 */
static volatile uint32_t s_compact_start_guard_us;     /**< 启动回调到子窗关闭的剩余微秒。 */

/**
 * @brief 在保留停止裕量的情况下向 SDK 提交紧凑 AD 项。
 * @param[in] record 非空紧凑记录，SDK 配置期间借用，正文最多 80 字节。
 * @param[in] until_us 当前计划或命令子窗终点，TCXO 微秒。
 * @return SDK 接受启动时为 true；仍有在途广播或时间不足时保持未提交。
 * @note 20 ms 广播预算及 5 ms 停止裕量为首轮台架参数，需空口测量。
 */
bool client_radio_compact_send(const h21e_record_t *record, uint64_t until_us)
{
    ++s_diag.compact_attempts;
    s_diag.compact_stage = 1U;
    uint8_t bytes[82]    = {0U, HRTD_J232_SLE_APP_DATA};
    if (record == NULL || record->length > sizeof(bytes) - 2U || s_compact_stop_us != 0U) {
        return false;
    }
    bytes[0] = (uint8_t)(record->length + 1U);
    memcpy(bytes + 2U, record->payload, record->length);
    sle_announce_data_t data          = {.announce_data_len = (uint16_t)(record->length + 2U),
                                         .announce_data     = bytes};
    const sle_announce_param_t params = {
        .announce_handle = COMPACT_ADV_ID, .announce_mode = SLE_ANNOUNCE_MODE_NONCONN_NONSCAN, .announce_level = SLE_ANNOUNCE_LEVEL_NORMAL, .announce_gt_role = SLE_ANNOUNCE_ROLE_T_NO_NEGO, .announce_interval_min = 64U, .announce_interval_max = 64U, .announce_channel_map = 7U, .announce_tx_power = 0x7F, .own_addr = s_hub};
    s_diag.compact_stage    = 2U;
    s_diag.compact_param_rc = (uint32_t)sle_set_announce_param(COMPACT_ADV_ID, &params);
    if (s_diag.compact_param_rc != ERRCODE_SUCC) {
        return false;
    }
    s_diag.compact_stage   = 3U;
    s_diag.compact_data_rc = (uint32_t)sle_set_announce_data(COMPACT_ADV_ID, &data);
    if (s_diag.compact_data_rc != ERRCODE_SUCC) {
        return false;
    }
    uint64_t now         = uapi_tcxo_get_us();
    s_diag.compact_stage = 4U;
    if (now + COMPACT_ADV_US + COMPACT_STOP_GUARD_US > until_us) {
        return false;
    }
    s_diag.compact_stage    = 5U;
    s_compact_deadline_us   = (uint32_t)until_us;
    s_diag.compact_start_rc = (uint32_t)sle_start_announce(COMPACT_ADV_ID);
    if (s_diag.compact_start_rc != ERRCODE_SUCC) {
        return false;
    }
    s_compact_stop_us = now + COMPACT_ADV_US;
    return true;
}

/**
 * @brief 在预算用完时结束短广播，成功后才允许提交下一帧。
 * @param[in] now_us 当前 TCXO 单调微秒。
 * @note 角色任务执行，SDK 暂拒绝停止时保留待停止标志并重试。
 */
void client_radio_compact_poll(uint64_t now_us)
{
    if (s_reboot_at && now_us >= s_reboot_at) hal_reboot_chip();
    if (s_compact_stop_us != 0U && now_us >= s_compact_stop_us) {
        s_diag.compact_stop_rc = (uint32_t)sle_stop_announce(COMPACT_ADV_ID);
        if (s_diag.compact_stop_rc == ERRCODE_SUCC) {
            s_compact_stop_us = 0U;
        }
    }
}

/**
 * @brief 记录 SDK 广播启动回调及相对本次广播子窗截止的时间。
 * @param[in] id SDK 广播句柄，只记录紧凑广播句柄。
 * @param[in] status 启动回调状态。
 */
static void on_compact_started(uint32_t id, errcode_t status)
{
    if (id == COMPACT_ADV_ID) {
        uint32_t remaining       = s_compact_deadline_us - (uint32_t)uapi_tcxo_get_us();
        s_compact_start_guard_us = remaining <= COMPACT_ADV_US * 3U ? remaining : 0U;
        s_compact_event_rc       = (uint32_t)status;
        ++s_compact_started;
    }
}

static uint8_t scan_node(const sle_addr_t *address)
{
    if (address->type != SLE_ADDRESS_TYPE_PUBLIC) return NO_NODE;
    const uint8_t node = j232_peer_node(address->addr, s_group);
    return node ? (uint8_t)(node - 1U) : NO_NODE;
}

/** @brief 用绑定地址在三路设备表中定位节点。 @param[in] address 来源地址。 @return 下标或 NO_NODE。 */
static uint8_t find_address(const sle_addr_t *address)
{
    for (uint8_t i = 0U; i < CLIENT_NODE_COUNT; ++i) {
        if (s_addresses[i].addr[5] && h21e_fw_addr_is(&s_addresses[i], address)) {
            return i;
        }
    }

    return NO_NODE;
}

/** @brief 查找当前占用 SDK 句柄的节点。 @param[in] connection SDK 句柄。 @return 下标或 NO_NODE。 */
static uint8_t find_connection(uint16_t connection)
{
    for (uint8_t i = 0U; i < CLIENT_NODE_COUNT; ++i) {
        if (s_peers[i].connected && s_peers[i].sdk.connection == connection) {
            return i;
        }
    }

    return NO_NODE;
}

/** @brief 在扫描或连接过程中限制只发起一个建链请求。 */
static void resume_scan(void)
{
    const sle_seek_param_t params = {
        .seek_phys     = SLE_SEEK_PHY_1M,
        .seek_type     = {SLE_SEEK_ACTIVE},
        .seek_interval = {DISCOVERY_INTERVAL},
        .seek_window   = {DISCOVERY_WINDOW}};

    if (s_seeking || s_connecting != NO_NODE) {
        return;
    }

    for (uint8_t i = 0U; i < CLIENT_NODE_COUNT; ++i) {
        if (!s_peers[i].connected) {
            sle_seek_param_t requested = params;

            ++s_diag.scan_requests;
            if (sle_set_seek_param(&requested) == ERRCODE_SUCC) {
                errcode_t status = sle_start_seek();

                s_diag.scan_last_status = (uint32_t)status;
                s_seeking               = status == ERRCODE_SUCC;
                if (s_seeking) {
                    ++s_diag.scan_request_ok;
                } else {
                    ++s_diag.scan_request_fail;
                }
            } else {
                s_diag.scan_last_status = 0U;
                ++s_diag.scan_request_fail;
            }

            return;
        }
    }
}

/** @brief 在 SDK 栈使能回调中发布启动结果。 @param[in] status 使能状态。 */
static void on_enabled(uint8_t status)
{
    const h21e_fw_event_t event = {.kind = FW_SLE_ENABLED, .status = status};

    s_diag.enable_status = status;
    s_diag.sdk_enabled   = status == ERRCODE_SUCC;
    (void)h21e_fw_event_post(&event, NULL);
}

/** @brief 只复制安装地址命中的探测，避免其它设备填满连接事件队列。 @param[in] result SDK 的扫描结果。 */
static void on_found(sle_seek_result_info_t *result)
{
    ++s_diag.scan_results;
    if (result != NULL && scan_node(&result->addr) != NO_NODE) {
        const h21e_fw_event_t event = {.kind = FW_SLE_SCAN_FOUND, .address = result->addr};

        ++s_diag.scan_matches;
        (void)h21e_fw_event_post(&event, NULL);
    }
}

/** @brief 记录扫描关闭结果，建链由任务发起。 @param[in] status SDK 状态码。 */
static void on_stopped(errcode_t status)
{
    const h21e_fw_event_t event = {.kind = FW_SLE_SCAN_STOPPED, .status = status};

    ++s_diag.scan_stops;
    s_diag.scan_last_status = (uint32_t)status;
    if (status == ERRCODE_SUCC) {
        ++s_diag.scan_stop_ok;
    } else {
        ++s_diag.scan_stop_fail;
    }
    (void)h21e_fw_event_post(&event, NULL);
}

/**
 * @brief 复制链路状态和地址，避免 SDK 回调中直接修改路由表。
 * @param[in] connection SDK 连接句柄。
 * @param[in] address SDK 提供的对端。
 * @param[in] state 链路状态。
 * @param[in] paired 当前和对端的配对状态。
 * @param[in] reason 断链原因。
 */
static void on_connection(uint16_t connection, const sle_addr_t *address, sle_acb_state_t state,
                          sle_pair_state_t paired, sle_disc_reason_t reason)
{
    if (address == NULL) {
        return;
    }

    const h21e_fw_event_t event = {
        .kind = FW_SLE_CONNECTION, .connection = connection, .address = *address, .status = (uint32_t)state, .detail = (uint16_t)paired, .disconnect_reason = (uint32_t)reason};

    (void)h21e_fw_event_post(&event, NULL);
}

/**
 * @brief 只有收到配对结果后才让任务交换 MTU。
 * @param[in] connection SDK 连接句柄。
 * @param[in] address 对端地址，由连接管理状态核对。
 * @param[in] status 配对结果。
 */
static void on_paired(uint16_t connection, const sle_addr_t *address, errcode_t status)
{
    (void)address;
    const h21e_fw_event_t event = {.kind = FW_SLE_PAIR, .connection = connection, .status = status};

    (void)h21e_fw_event_post(&event, NULL);
}

/**
 * @brief 将 MTU 回调的原始客户端 ID、结果和协商值交给角色任务核对。
 * @param[in] client_id SDK 客户端实例。
 * @param[in] connection SDK 连接句柄。
 * @param[in] mtu 交换所得参数，失败回调允许为空。
 * @param[in] status SDK 协商状态。
 */
static void on_mtu(uint8_t client_id, uint16_t connection, ssap_exchange_info_t *mtu, errcode_t status)
{
    /* 该类事件不依赖到达时刻，复用元数据携带 SDK 返回的客户端 ID。 */
    const h21e_fw_event_t event = {
        .kind = FW_SLE_MTU, .connection = connection, .detail = mtu != NULL ? mtu->mtu_size : 0U, .status = status, .client_id = client_id};

    (void)h21e_fw_event_post(&event, NULL);
}

/**
 * @brief 只登记支持通知的 HRTD-J232 属性。
 * @param[in] client_id SDK 客户端实例。
 * @param[in] connection SDK 连接句柄。
 * @param[in] property 被发现的属性。
 * @param[in] status 查找状态。
 */
static void on_property(uint8_t client_id, uint16_t connection,
                        ssapc_find_property_result_t *property, errcode_t status)
{
    (void)client_id;
    if (status == ERRCODE_SUCC && property != NULL &&
        h21e_fw_uuid_is(&property->uuid, HRTD_J232_SLE_VALUE) &&
        (property->operate_indication & SSAP_OPERATE_INDICATION_BIT_NOTIFY) != 0U) {
        const h21e_fw_event_t event = {
            .kind = FW_SLE_PROPERTY, .connection = connection, .detail = property->handle};

        (void)h21e_fw_event_post(&event, NULL);
    }
}

/**
 * @brief 发布属性发现结束事件，以便任务提交订阅操作。
 * @param[in] client_id SDK 客户端实例。
 * @param[in] connection SDK 连接句柄。
 * @param[in] result SDK 查找结果。
 * @param[in] status 查找完成状态。
 */
static void on_discovered(uint8_t client_id, uint16_t connection,
                          ssapc_find_structure_result_t *result, errcode_t status)
{
    (void)result;
    (void)client_id;
    const h21e_fw_event_t event = {
        .kind = FW_SLE_DISCOVERED, .connection = connection, .status = status};

    (void)h21e_fw_event_post(&event, NULL);
}

/**
 * @brief 从写回执中筛选客户端配置描述符的订阅结果。
 * @param[in] client_id SDK 客户端实例。
 * @param[in] connection SDK 连接句柄。
 * @param[in] result SDK 写回执。
 * @param[in] status 订阅结果。
 */
static void on_write(uint8_t client_id, uint16_t connection, ssapc_write_result_t *result, errcode_t status)
{
    (void)client_id;
    if (result != NULL) {
        s_diag.write_callback_status = status;
        s_diag.write_callback_handle = result->handle;
        s_diag.write_callback_type   = result->type;
        const h21e_fw_event_t event  = {
            .kind = FW_SLE_WRITE_DONE, .connection = connection, .detail = result->handle, .status = status};

        (void)h21e_fw_event_post(&event, NULL);
    }
}

/**
 * @brief 在 SDK 释放通知缓冲之前复制实际值。
 * @param[in] client_id SDK 客户端实例。
 * @param[in] connection SDK 连接句柄。
 * @param[in] value SDK 通知参数。
 * @param[in] status SDK 通知状态。
 */
static void on_value(uint8_t client_id, uint16_t connection, ssapc_handle_value_t *value, errcode_t status)
{
    (void)client_id;
    if (status == ERRCODE_SUCC && value != NULL) {
        const h21e_fw_event_t event = {
            .kind = FW_SLE_VALUE, .connection = connection, .detail = value->handle, .length = value->data_len, .now_us = (uint32_t)uapi_tcxo_get_us()};

        (void)h21e_fw_event_post(&event, value->data);
    }
}

/**
 * @brief 使用真实 PHY 协商结果尝试 MCS，失败时保持 SDK 已生效的档位。
 * @param[in] connection SDK 连接句柄。
 * @param[in] status PHY 回调状态。
 * @param[in] phy 实际双向物理层参数。
 */
static void on_phy(uint16_t connection, errcode_t status, const sle_set_phy_t *phy)
{
    (void)h21e_sdk_apply_mcs(connection, phy, status);
}

/** @brief Client 只持久化所管理的组，三相设备地址在扫描时获取。 */
static uint16_t load_group(void)
{
    uint16_t length = 0U;
    uint8_t data[4];
    if (uapi_nv_read(J232_GROUP_KEY, sizeof(data), &length, data) != ERRCODE_SUCC ||
        length != sizeof(data) || (j232_read_le16(data) ^ j232_read_le16(data + 2)) != UINT16_MAX) return 0U;
    return j232_read_le16(data);
}

uint16_t client_radio_group(void) { return s_group; }

uint16_t client_radio_device(uint8_t node)
{
    if (!node || node > CLIENT_NODE_COUNT || !s_peers[node - 1U].connected) return 0U;
    return j232_read_le16(s_addresses[node - 1U].addr + 3);
}

bool client_radio_select(uint16_t group)
{
    if (!group || s_reboot_at) return false;
    if (group == s_group) return true;
    uint8_t data[4];
    j232_write_le16(data, group);
    j232_write_le16(data + 2, (uint16_t)~group);
    if (uapi_nv_write(J232_GROUP_KEY, data, sizeof(data)) != ERRCODE_SUCC) return false;
    const errcode_t rc = uapi_nv_flush();
    if ((rc != ERRCODE_SUCC && rc != ERRCODE_NOT_SUPPORT) || load_group() != group) return false;
    s_reboot_at = uapi_tcxo_get_us() + 500000U;
    return true;
}

/**
 * @brief 注册设备、发现和连接回调，向 SDK 提交 SLE 启用请求。
 * @return 所有回调及启用请求已受理时为 true。
 * @note SSAP 回调由角色任务在 SLE 启用成功后注册。
 */
bool client_radio_start(void)
{
    s_group = load_group();
    if (!s_group) s_group = 1U;
    j232_address(s_hub.addr, (j232_identity_t){0U, s_group, 0U});
    static sle_dev_manager_callbacks_t s_device = {.sle_enable_cb = on_enabled};
    static sle_announce_seek_callbacks_t s_seek = {
        .announce_enable_cb = on_compact_started, .seek_result_cb = on_found, .seek_disable_cb = on_stopped};
    static sle_connection_callbacks_t s_connection = {
        .connect_state_changed_cb = on_connection, .pair_complete_cb = on_paired, .set_phy_cb = on_phy};
    return sle_dev_manager_register_callbacks(&s_device) == ERRCODE_SUCC &&
           sle_announce_seek_register_callbacks(&s_seek) == ERRCODE_SUCC &&
           sle_connection_register_callbacks(&s_connection) == ERRCODE_SUCC &&
           enable_sle() == ERRCODE_SUCC;
}

/**
 * @brief 在 SLE 启用后先注册 SSAP 客户端，再安装回调并开始扫描。
 * @note 在角色任务中串行执行，回调安装发生在客户端实例初始化完成后。
 */
static void start_ssap_client(void)
{
    static ssapc_callbacks_t s_ssap = {
        .ssapc_find_property_cbk = on_property, .find_structure_cmp_cb = on_discovered, .write_cfm_cb = on_write, .exchange_info_cb = on_mtu, .notification_cb = on_value};
    sle_uuid_t uuid = h21e_fw_uuid(HRTD_J232_SLE_SERVICE);

    s_diag.ssap_client_status = (uint32_t)ssapc_register_client(&uuid, &s_client_id);
    if (s_diag.ssap_client_status != ERRCODE_SUCC) {
        return;
    }
    s_diag.ssap_client_id       = s_client_id;
    s_diag.ssap_callback_status = (uint32_t)ssapc_register_callbacks(&s_ssap);
    if (s_diag.ssap_callback_status == ERRCODE_SUCC) {
        resume_scan();
    }
}

/**
 * @brief 向已配对连接发起 MTU 交换并记录请求是否被 SDK 受理。
 * @param[in] connection 当前一代已配对连接的 SDK 句柄。
 * @note 同步返回码和异步回调分别计入诊断；PHY 尝试保持独立。
 */
static void exchange_info(uint16_t connection)
{
    ssap_exchange_info_t info = {.mtu_size = HRTD_J232_SLE_MTU, .version = 1U};

    ++s_diag.mtu_requests;
    s_diag.mtu_request_status = (uint32_t)ssapc_exchange_info_req(s_client_id, connection, &info);
    (void)h21e_sdk_request_phy(connection);
}

/**
 * @brief 核对安装地址，创建新连接代数或撤销已经断开的节点。
 * @param[in,out] client 角色路由表。
 * @param[in] event 非空 SDK 状态副本，包含配对状态和断链原因。
 * @param[out] report 断链时的 UART 报告。
 * @return 断链并撤销已在线连接为 true。
 * @note 仅在 SDK 报告尚未配对时发起配对；正在配对时等候已有请求完成。
 */
static bool handle_connection(h21e_client_t *client, const h21e_fw_event_t *event, h21e_record_t *report)
{
    uint8_t node = find_address(&event->address);

    if (node == NO_NODE) {
        if (event->status == SLE_ACB_STATE_CONNECTED) {
            (void)sle_disconnect_remote_device(&event->address);
        }

        return false;
    }

    client_radio_peer_t *peer = &s_peers[node];

    if (s_connecting == node) {
        s_connecting = NO_NODE;
    }

    if (event->status == SLE_ACB_STATE_CONNECTED && !peer->connected) {
        ++s_diag.connected_events;
        s_diag.connected_pair_state = (uint8_t)event->detail;
        peer->connected             = true;
        peer->sdk.connection        = event->connection;
        peer->sdk.client_id         = s_client_id;
        peer->sdk.property          = 0U;
        peer->maximum               = 0U;
        peer->generation            = h21e_generation_next(peer->generation);
        if (event->detail == SLE_PAIR_PAIRED) {
            exchange_info(event->connection);
        } else if (event->detail == SLE_PAIR_NONE) {
            ++s_diag.pair_requests;
            s_diag.pair_request_status = (uint32_t)sle_pair_remote_device(&event->address);
        }

        resume_scan();
    } else if (event->status == SLE_ACB_STATE_DISCONNECTED && peer->connected &&
               peer->sdk.connection == event->connection) {
        ++s_diag.disconnected_events;
        s_diag.disconnect_reason = event->disconnect_reason;
        peer->connected          = false;
        s_diag.online_mask &= (uint8_t)~(1U << node);
        bool removed = client_set_peer(client, node + 1U, peer->generation, NULL);

        resume_scan();
        if (removed) {
            h21e_fw_link_report(report, false, (uint8_t)event->disconnect_reason, peer->generation);
            return true;
        }
    } else {
        resume_scan();
    }

    return false;
}

/**
 * @brief 处理配对及 SSAP 协商状态，只有完成通知订阅才发布连接可用。
 * @param[in,out] client 角色路由表。
 * @param[in] event SDK 事件副本。
 * @param[out] report 链路或业务数据报告。
 * @return 是否产生 UART 报告。
 */
static bool handle_ssap(h21e_client_t *client, const h21e_fw_event_t *event, h21e_record_t *report)
{
    uint8_t node = find_connection(event->connection);

    switch (event->kind) {
        case FW_SLE_PAIR:
            s_diag.pair_callback_status = event->status;
            if (event->status == ERRCODE_SUCC) {
                ++s_diag.pair_ok;
            } else {
                ++s_diag.pair_fail;
            }
            break;
        case FW_SLE_MTU:
            s_diag.mtu_callback_status    = event->status;
            s_diag.mtu_callback_client_id = (uint8_t)event->client_id;
            s_diag.mtu_callback_size      = event->detail;
            if (event->status == ERRCODE_SUCC &&
                event->detail > HRTD_J232_SLE_VALUE_RESERVE) {
                ++s_diag.mtu_ok;
            } else {
                ++s_diag.mtu_fail;
                return false;
            }
            break;
        case FW_SLE_PROPERTY:
            if (event->status == ERRCODE_SUCC) {
                ++s_diag.property_events;
            }
            break;
        case FW_SLE_DISCOVERED:
            if (event->status == ERRCODE_SUCC) {
                ++s_diag.discover_ok;
            } else {
                ++s_diag.discover_fail;
            }
            break;
        case FW_SLE_WRITE_DONE:
            if (event->status == ERRCODE_SUCC) {
                ++s_diag.subscribe_ok;
            } else {
                ++s_diag.subscribe_fail;
            }
            break;
        case FW_SLE_VALUE:
            if (event->status == ERRCODE_SUCC) {
                ++s_diag.value_events;
            }
            break;
        default:
            break;
    }

    if (node == NO_NODE || event->status != ERRCODE_SUCC) {
        return false;
    }

    client_radio_peer_t *peer = &s_peers[node];
    switch (event->kind) {
        case FW_SLE_PAIR:
            exchange_info(event->connection);
            break;
        case FW_SLE_MTU: {
            ssapc_find_structure_param_t find = {
                .type = SSAP_FIND_TYPE_PROPERTY, .start_hdl = 1U, .end_hdl = UINT16_MAX};

            if (event->detail > HRTD_J232_SLE_VALUE_RESERVE) {
                peer->maximum = event->detail - HRTD_J232_SLE_VALUE_RESERVE;
                (void)ssapc_find_structure(s_client_id, event->connection, &find);
            }
            break;
        }
        case FW_SLE_PROPERTY:
            peer->sdk.property = event->detail;
            break;
        case FW_SLE_DISCOVERED: {
            uint8_t notify[]            = {1U, 0U};
            ssapc_write_param_t request = {.handle = peer->sdk.property, .data = notify, .type = SSAP_DESCRIPTOR_CLIENT_CONFIGURATION, .data_len = sizeof(notify)};

            if (peer->sdk.property != 0U) {
                ++s_diag.write_requests;
                s_diag.write_request_status = (uint32_t)ssapc_write_req(0U, event->connection, &request);
            }
            break;
        }
        case FW_SLE_WRITE_DONE:
            if (event->detail == peer->sdk.property ||
                event->detail == (uint16_t)(peer->sdk.property + 1U)) {
                h21e_sender_t sender = client_sdk_sender(&peer->sdk, peer->maximum);

                if (client_set_peer(client, node + 1U, peer->generation, &sender)) {
                    s_diag.online_mask |= (uint8_t)(1U << node);
                    h21e_fw_link_report(report, true, 0U, peer->generation);
                    return true;
                }
            }
            break;
        case FW_SLE_VALUE: {
            h21e_client_rx_t frame = {event->data, event->length, event->now_us};

            return event->detail == peer->sdk.property &&
                   client_receive_value(client, node + 1U, peer->generation, &frame, report);
        }
        default:
            break;
    }
    return false;
}

/**
 * @brief 消费一次 SDK 事件，注册成功前先将本机地址设为台架汇集端地址。
 * @param[in,out] client 非空路由表，由角色任务串行更新。
 * @param[out] report 非空报告缓冲，仅产生完整上报时写入。
 * @return 生成 UART 报告时为 true。
 */
bool client_radio_step(h21e_client_t *client, h21e_record_t *report)
{
    h21e_fw_event_t event = {0};

    if (!h21e_fw_event_take(&event)) {
        return false;
    }

    ++s_diag.event_count;
    s_diag.last_event_kind   = (uint32_t)event.kind;
    s_diag.last_event_status = event.status;

    switch (event.kind) {
        case FW_SLE_ENABLED: {
            sle_addr_t local = s_hub;

            if (event.status != ERRCODE_SUCC || sle_set_local_addr(&local) != ERRCODE_SUCC) {
                return false;
            }
#if defined(CONFIG_HRTD_J232_TEST_CLEAR_PAIR)
            if (!s_diag.pair_clear_attempted) {
                s_diag.pair_clear_status    = (uint32_t)sle_remove_all_pairs();
                s_diag.pair_clear_attempted = true;
            }
#endif
            sle_sec_params_t security = {
                .io_capability = SLE_IO_CAPABILITY_NOINPUT_NOOUTPUT,
                .pair_binding  = SLE_PAIRING_BINDING,
                .defend_mitm   = SLE_PAIRING_NO_DEFEND_MITM,
                .privacy       = SLE_PRIVACY_DISABLE};

            s_diag.security_status = (uint32_t)sle_set_sec_param(&security);
            start_ssap_client();
            return false;
        }
        case FW_SLE_SCAN_FOUND: {
            uint8_t node = scan_node(&event.address);

            if (s_seeking && s_connecting == NO_NODE && node != NO_NODE &&
                !s_peers[node].connected && sle_stop_seek() == ERRCODE_SUCC) {
                s_addresses[node] = event.address;
                s_connecting = node;
            }
            return false;
        }
        case FW_SLE_SCAN_STOPPED:
            s_seeking = false;
            if (s_connecting != NO_NODE) {
                sle_addr_t address = s_addresses[s_connecting];
                errcode_t status   = ERRCODE_FAIL;

                ++s_diag.connect_requests;
                if (event.status == ERRCODE_SUCC) {
                    status = sle_connect_remote_device(&address);
                }
                s_diag.connect_last_status = (uint32_t)status;
                if (status == ERRCODE_SUCC) {
                    ++s_diag.connect_request_ok;
                    return false;
                }
                ++s_diag.connect_request_fail;
                s_connecting = NO_NODE;
            }
            resume_scan();
            return false;
        case FW_SLE_CONNECTION:
            return handle_connection(client, &event, report);
        default:
            return handle_ssap(client, &event, report);
    }
}

/**
 * @brief 读取 Client SLE 扫描/连接诊断快照。
 * @param[out] out 非空输出。
 */
void client_radio_get_diag(client_radio_diag_t *out)
{
    if (out == NULL) {
        return;
    }

    *out                         = s_diag;
    out->compact_started         = s_compact_started;
    out->compact_start_event_rc  = s_compact_event_rc;
    out->compact_start_offset_us = s_compact_start_guard_us;
    out->seeking                 = s_seeking;
    out->connecting              = s_connecting == NO_NODE ? 0U : (uint8_t)(s_connecting + 1U);
    out->connected_mask          = 0U;
    for (uint8_t i = 0U; i < CLIENT_NODE_COUNT; ++i) {
        if (s_peers[i].connected) {
            out->connected_mask |= (uint8_t)(1U << i);
        }
    }
    out->event_dropped = h21e_fw_event_dropped();
}
