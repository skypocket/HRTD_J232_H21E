/**
 * @file server_radio.c
 * @brief Server 板级 SLE 服务、通知和被动扫描
 * @details 只接受绑定汇集端的连接与广播。SDK 回调发布事件，透传路径使用收到空口数据时的本地时刻。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "server_radio.h"
#include "server_install.h"
#include "server_sdk.h"
#include "h21e_fw_role.h"
#include "h21e_fw_service.h"
#include "h21e_sdk_phy.h"
#include "hrtd_j232_version.h"
#include "sle_connection_manager.h"
#include "sle_device_discovery.h"
#include "sle_device_manager.h"
#include "sle_ssap_server.h"
#include "soc_osal.h"
#include "tcxo.h"

#include <string.h>

enum {
    ANNOUNCE_ID   = 1U,
    SCAN_INTERVAL = 32U,
    SCAN_WINDOW   = 32U,
    ADV_INTERVAL  = 200U
};

static sle_addr_t s_hub = {.type = SLE_ADDRESS_TYPE_PUBLIC};
static j232_identity_t s_identity;
static server_sdk_peer_t s_peer;             /**< SDK 服务属性和当前连接，任务更新。 */
static uint16_t s_supported_value;           /**< 经协商和开销扣减后的值长。 */
static uint32_t s_generation;                /**< 每次接受新的物理连接后递增。 */
static bool s_service_ready;                 /**< SDK 已确认服务启用。 */
static uint16_t s_service_handle;            /**< 本次注册的服务句柄。 */
static bool s_advertising;                   /**< 当前已请求开启连接广播。 */
static bool s_scan_stopping;                 /**< 等待 SDK 确认上一轮扫描已停止。 */
static volatile bool s_scan_stop_event;      /**< 停扫结果独立于通用事件队列保存。 */
static errcode_t s_scan_stop_result;         /**< 停扫回调结果，由中断锁保护。 */
static bool s_scan_requested;                /**< 已请求开启扫描。 */
static bool s_scan_ready;                    /**< SDK 回调确认被动扫描已经开启。 */
static volatile uint32_t s_scan_reports;     /**< 原始扫描回调次数。 */
static volatile uint32_t s_scan_hub_reports; /**< 地址通过筛选的扫描结果数。 */
static volatile uint32_t s_scan_app_reports; /**< 命中应用 AD 项的扫描结果数。 */
static volatile uint32_t s_scan_enqueued;    /**< 成功进入角色队列的扫描结果数。 */
static uint32_t s_scan_forwarded;            /**< 角色生成 COMPACT_RX 的次数。 */
static uint32_t s_scan_ready_count;          /**< SDK 确认扫描就绪的次数。 */
static uint32_t s_scan_last_rc;              /**< 最近的扫描配置、启动或回调返回码。 */
static uint32_t s_scan_ready_window;         /**< 最近一次扫描就绪对应的窗口号。 */
static uint32_t s_scan_ready_offset;         /**< 就绪回调相对窗口开启的有符号微秒差。 */
static uint32_t s_scan_rx_window;            /**< 最近一次处理应用广播时的窗口号。 */
static uint32_t s_scan_rx_offset;            /**< 应用广播回调相对窗口开启的有符号微秒差。 */
static bool s_connected;                     /**< 当前存在绑定连接。 */
static bool s_subscribed;                    /**< 对端已成功写入通知订阅。 */
static volatile uint32_t s_access;           /**< 回调校验用连接号加一，零表示无获准连接。 */
static bool s_awake;                         /**< 最近一次唤醒状态。 */
static bool s_scan_window;                   /**< 最近一次扫描窗口状态。 */
static bool s_allowed;                       /**< 最近一次广播/扫描许可状态。 */
static uint8_t s_adv_fail_stage;             /**< 最近广播失败阶段。 */
static uint32_t s_adv_last_status;           /**< 最近广播失败返回码。 */
static uint32_t s_adv_attempts;              /**< 广播启动尝试数。 */
static uint32_t s_adv_ok;                    /**< 广播启动成功数。 */
static uint32_t s_adv_fail;                  /**< 广播启动失败数。 */
static uint32_t s_write_calls;               /**< on_write 回调到达次数。 */
static uint32_t s_write_accepts;             /**< on_write 回调接受次数。 */
static uint32_t s_write_last_status;         /**< 最近一次 on_write 的 SDK 状态。 */
static uint16_t s_write_handle;              /**< 最近一次写请求句柄。 */
static uint16_t s_write_length;              /**< 最近一次写请求长度。 */
static uint8_t s_write_type;                 /**< 最近一次写请求类型。 */
static uint32_t s_pair_status;               /**< 最近一次配对回调状态。 */
static uint32_t s_auth_status;               /**< 最近一次认证回调状态。 */
static uint8_t s_pair_events;                /**< 配对回调累计次数。 */
static uint8_t s_auth_events;                /**< 认证回调累计次数。 */
static uint8_t s_auth_algo;                  /**< 最近一次认证算法。 */
static uint8_t s_auth_bond;                  /**< 最近一次认证绑定标志。 */
static uint8_t s_auth_integrity;             /**< 最近一次认证完整性标志。 */
static uint16_t s_descriptor_handle;         /**< CCC 描述符句柄，回调取得时有效。 */
static uint32_t s_sec_status;                /**< 安全参数设置返回码。 */
static uint32_t s_clear_status;              /**< 清绑定操作返回码。 */
static uint64_t s_adv_retry_us;              /**< 广播失败后的下一次重试时刻。 */

/** @brief 发布协议栈使能结果，服务创建在角色任务完成。 @param[in] status SDK 状态。 */
static void on_enabled(uint8_t status)
{
    const h21e_fw_event_t event = {.kind = FW_SLE_ENABLED, .status = status};

    (void)h21e_fw_event_post(&event, NULL);
}

/**
 * @brief 广播启停共用的 SDK 通知，回调中不重复推进任务维护的广播状态。
 * @param[in] announce_id SDK 广播实例编号，本回调不保存。
 * @param[in] status 本次启停结果，由事件泵管理重试。
 */
static void on_announce_changed(uint32_t announce_id, errcode_t status)
{
    (void)announce_id;
    (void)status;
}

/**
 * @brief 设备公开结束回调。
 * @param[in] announce_id SDK 报告的广播实例，状态由任务更新。
 */
static void on_announce_terminal(uint32_t announce_id)
{
    (void)announce_id;
}

/**
 * @brief 发布服务可用状态，服务未成功启动前不发送发现广播。
 * @param[in] server_id SDK 服务实例。
 * @param[in] handle 新服务的句柄。
 * @param[in] status 服务创建结果。
 */
static void on_service(uint8_t server_id, uint16_t handle, errcode_t status)
{
    (void)server_id;
    (void)handle;
    const h21e_fw_event_t event = {.kind = FW_SLE_DISCOVERED, .status = status};

    (void)h21e_fw_event_post(&event, NULL);
}

/**
 * @brief 捕获空口连接变更。断链回调立即撤销旧物理连接的写入权限。
 * @param[in] connection SDK 连接句柄。
 * @param[in] addr 物理地址。
 * @param[in] state 链路状态。
 * @param[in] paired 配对状态。
 * @param[in] reason SDK 断开原因。
 */
static void on_connection(uint16_t connection, const sle_addr_t *addr, sle_acb_state_t state,
                          sle_pair_state_t paired, sle_disc_reason_t reason)
{
    if (addr == NULL) {
        return;
    }

    if (state == SLE_ACB_STATE_DISCONNECTED && s_access == (uint32_t)connection + 1U) {
        s_access = 0U;
    }

    const h21e_fw_event_t event = {
        .kind = FW_SLE_CONNECTION, .connection = connection, .address = *addr, .status = (uint32_t)state, .detail = (uint16_t)paired, .disconnect_reason = (uint32_t)reason};
    (void)h21e_fw_event_post(&event, NULL);
}

/**
 * @brief 绑定地址配对成功后允许 SDK 接收写属性，将状态发布给任务。
 * @param[in] connection SDK 连接句柄。
 * @param[in] addr 配对对端。
 * @param[in] status SDK 配对状态。
 */
static void on_paired(uint16_t connection, const sle_addr_t *addr, errcode_t status)
{
    s_pair_status = (uint32_t)status;
    if (s_pair_events < UINT8_MAX) {
        ++s_pair_events;
    }
    if (status == ERRCODE_SUCC && addr != NULL && h21e_fw_addr_is(&s_hub, addr)) {
        s_access                       = (uint32_t)connection + 1U;
        ssap_exchange_info_t parameter = {0};

        parameter.mtu_size = HRTD_J232_SLE_MTU;
        parameter.version  = 1U;
        (void)ssaps_set_info(s_peer.server_id, &parameter);
    }
}

/**
 * @brief 记录首次配对或回连时的认证完成结果。
 * @param[in] connection SDK 连接句柄。
 * @param[in] addr 对端地址。
 * @param[in] status 认证结果。
 * @param[in] evt 认证参数，可能为空。
 */
static void on_auth(uint16_t connection, const sle_addr_t *addr, errcode_t status,
                    const sle_auth_info_evt_t *evt)
{
    (void)connection;
    (void)addr;
    s_auth_status = (uint32_t)status;
    if (s_auth_events < UINT8_MAX) {
        ++s_auth_events;
    }
    if (evt != NULL) {
        s_auth_algo      = evt->crypto_algo;
        s_auth_bond      = evt->is_bond;
        s_auth_integrity = evt->integr_chk_ind;
    }
}

/**
 * @brief 记录 SDK 实际分配的 CCC 描述符句柄。
 * @param[in] server_id SDK 服务实例。
 * @param[in] uuid 描述符 UUID。
 * @param[in] service_handle 服务句柄。
 * @param[in] descriptor_handle SDK 报告的描述符句柄。
 * @param[in] status 注册结果。
 */
static void on_descriptor_added(uint8_t server_id, sle_uuid_t *uuid, uint16_t service_handle,
                                uint16_t descriptor_handle, errcode_t status)
{
    (void)uuid;
    (void)service_handle;
    if (server_id == s_peer.server_id && status == ERRCODE_SUCC) {
        s_descriptor_handle = descriptor_handle;
    }
    const h21e_fw_event_t event = {.kind = FW_SLE_DESCRIPTOR, .status = status};

    (void)h21e_fw_event_post(&event, NULL);
}

/**
 * @brief 发布绑定连接的实际 MTU，以便发送层分段。
 * @details SDK 的全局 MTU 回调使用服务号 0。任务仍按当前连接句柄和协商状态校验事件。
 * @param[in] server_id SDK 报告的服务实例号，全局回调为 0。
 * @param[in] connection SDK 连接句柄。
 * @param[in] info 实际协商结果。
 * @param[in] status SDK 结果。
 */
static void on_mtu(uint8_t server_id, uint16_t connection, ssap_exchange_info_t *info, errcode_t status)
{
    if ((server_id == 0U || server_id == s_peer.server_id) && info != NULL) {
        const h21e_fw_event_t event = {
            .kind = FW_SLE_MTU, .connection = connection, .status = status, .detail = info->mtu_size};
        (void)h21e_fw_event_post(&event, NULL);
    }
}

/**
 * @brief 确认 SDK 写请求只来自绑定且已配对的连接，ACK 表示已进入本地接收队列。
 * @param[in] server_id SDK 服务实例。
 * @param[in] connection SDK 连接句柄。
 * @param[in] request SDK 传入的暂借写请求。
 * @param[in] status SDK 状态。
 */
static void on_write(uint8_t server_id, uint16_t connection, ssaps_req_write_cb_t *request, errcode_t status)
{
    if (server_id != s_peer.server_id) {
        return;
    }

    if (s_write_calls < UINT32_MAX) {
        ++s_write_calls;
    }
    s_write_last_status = (uint32_t)status;
    if (request != NULL) {
        s_write_handle = request->handle;
        s_write_type   = (uint8_t)request->type;
        s_write_length = (uint16_t)request->length;
    }
    if (request == NULL) {
        return;
    }

    bool accepted = false;

    if (status == ERRCODE_SUCC && s_access == (uint32_t)connection + 1U &&
        request->value != NULL) {
        bool subscribe = request->type == SSAP_DESCRIPTOR_CLIENT_CONFIGURATION && request->length == 2U &&
                         (request->handle == s_peer.property ||
                          request->handle == (uint16_t)(s_peer.property + 1U));
        bool value     = request->type == SSAP_PROPERTY_TYPE_VALUE &&
                         request->handle == s_peer.property &&
                         request->length >= H21E_SLE_HEADER + H21E_CRC_SIZE;

        if (subscribe || value) {
            const h21e_fw_event_t event = {
                .kind = subscribe ? FW_SLE_WRITE_DONE : FW_SLE_VALUE, .connection = connection, .detail = request->handle, .length = request->length, .now_us = (uint32_t)uapi_tcxo_get_us()};

            accepted = h21e_fw_event_post(&event, request->value);
        }
    }

    if (accepted && s_write_accepts < UINT32_MAX) {
        ++s_write_accepts;
    }
    if (request->need_rsp) {
        ssaps_send_rsp_t response = {.request_id = request->request_id, .status = accepted ? 0U : 1U};

        (void)ssaps_send_response(server_id, connection, &response);
    }
}

/** @brief 报告 SDK 扫描已真正启用。 @param[in] status SDK 状态。 */
static void on_scan_started(errcode_t status)
{
    const h21e_fw_event_t event = {
        .kind = FW_SLE_SCAN_READY, .status = status, .now_us = (uint32_t)uapi_tcxo_get_us()};

    (void)h21e_fw_event_post(&event, NULL);
}

/** @brief 报告 SDK 扫描已关闭。 @param[in] status SDK 状态。 */
static void on_scan_stopped(errcode_t status)
{
    unsigned int saved = osal_irq_lock();
    s_scan_stop_result = status;
    s_scan_stop_event  = true;
    osal_irq_restore(saved);
    h21e_fw_server_notify();
}

/** @brief 校验广告项边界，只提取绑定汇集端的应用数据项。 @param[in] result SDK 扫描结果。 */
static void on_scan_data(sle_seek_result_info_t *result)
{
    ++s_scan_reports;
    if (result == NULL || result->data == NULL || !h21e_fw_addr_is(&s_hub, &result->addr)) {
        return;
    }
    ++s_scan_hub_reports;

    for (size_t index = 0U; index < result->data_length;) {
        size_t length = result->data[index];

        if (length == 0U || length >= result->data_length - index) {
            return;
        }

        if (result->data[index + 1U] == HRTD_J232_SLE_APP_DATA && length > 1U) {
            ++s_scan_app_reports;
            const h21e_fw_event_t event = {
                .kind = FW_SLE_BROADCAST, .length = (uint16_t)(length - 1U), .now_us = (uint32_t)uapi_tcxo_get_us()};

            if (h21e_fw_event_post(&event, result->data + index + 2U)) {
                ++s_scan_enqueued;
            }
        }

        index += length + 1U;
    }
}

/**
 * @brief 高速档更新后请求 MCS8，实际档位仍由 SDK 决定。
 * @param[in] connection SDK 连接句柄。
 * @param[in] status SDK PHY 协商状态。
 * @param[in] phy 实际协商参数。
 */
static void on_phy(uint16_t connection, errcode_t status, const sle_set_phy_t *phy)
{
    (void)h21e_sdk_apply_mcs(connection, phy, status);
}

/**
 * @brief 把 SDK 服务、连接和被动扫描回调接到统一事件队列。
 * @return SDK 受理时为 true。
 */
bool server_radio_start(j232_identity_t identity)
{
    s_identity = identity;
    j232_address(s_hub.addr, (j232_identity_t){0U, identity.group, 0U});
    static sle_dev_manager_callbacks_t s_device = {.sle_enable_cb = on_enabled};
    static sle_announce_seek_callbacks_t s_seek = {
        .announce_enable_cb = on_announce_changed, .announce_disable_cb = on_announce_changed, .announce_terminal_cb = on_announce_terminal, .seek_enable_cb = on_scan_started, .seek_disable_cb = on_scan_stopped, .seek_result_cb = on_scan_data};
    static sle_connection_callbacks_t s_connections = {
        .connect_state_changed_cb = on_connection, .pair_complete_cb = on_paired, .auth_complete_cb = on_auth, .set_phy_cb = on_phy};
    static ssaps_callbacks_t s_service = {
        .start_service_cb = on_service, .mtu_changed_cb = on_mtu, .add_descriptor_cb = on_descriptor_added, .write_request_cb = on_write};

    return sle_dev_manager_register_callbacks(&s_device) == ERRCODE_SUCC &&
           sle_announce_seek_register_callbacks(&s_seek) == ERRCODE_SUCC &&
           sle_connection_register_callbacks(&s_connections) == ERRCODE_SUCC &&
           ssaps_register_callbacks(&s_service) == ERRCODE_SUCC &&
           enable_sle() == ERRCODE_SUCC;
}

/**
 * @brief 注册主服务、要求链路加密的双向传输属性及用于开启通知的 CCC 描述符。
 * @details SDK 根据描述符自身的 CCC 写入位决定是否接受订阅请求。
 * @return 本机地址、服务、属性、描述符请求和 MTU 配置均被 SDK 受理时返回 true。
 */
static bool register_service(void)
{
    sle_addr_t local               = {.type = SLE_ADDRESS_TYPE_PUBLIC};
    j232_address(local.addr, s_identity);
    sle_uuid_t uuid                = h21e_fw_uuid(HRTD_J232_SLE_SERVICE);
    uint16_t service               = 0U;
    uint8_t value[]                = {0U, 0U};
    ssaps_property_info_t property = {
        .uuid               = h21e_fw_uuid(HRTD_J232_SLE_VALUE),
        .permissions        = SSAP_PERMISSION_READ | SSAP_PERMISSION_WRITE | SSAP_PERMISSION_ENCRYPTION_NEED,
        .operate_indication = SSAP_OPERATE_INDICATION_BIT_READ |
                              SSAP_OPERATE_INDICATION_BIT_WRITE | SSAP_OPERATE_INDICATION_BIT_NOTIFY |
                              SSAP_OPERATE_INDICATION_BIT_DESCRIPTOR_CLIENT_CONFIGURATION_WRITE,
        .value_len          = sizeof(value),
        .value              = value};
    ssaps_desc_info_t descriptor = {
        .type               = SSAP_DESCRIPTOR_CLIENT_CONFIGURATION,
        .permissions        = SSAP_PERMISSION_READ | SSAP_PERMISSION_WRITE,
        .operate_indication = SSAP_OPERATE_INDICATION_BIT_READ | SSAP_OPERATE_INDICATION_BIT_WRITE |
                              SSAP_OPERATE_INDICATION_BIT_DESCRIPTOR_CLIENT_CONFIGURATION_WRITE,
        .value              = value,
        .value_len          = sizeof(value)};
    ssap_exchange_info_t mtu = {.mtu_size = HRTD_J232_SLE_MTU, .version = 1U};

    if (sle_set_local_addr(&local) != ERRCODE_SUCC) {
        return false;
    }
#if defined(CONFIG_HRTD_J232_TEST_CLEAR_PAIR)
    static bool s_clear_attempted; /**< 只在本次启动的首次服务注册前清除汇集端。 */
    if (s_identity.node == 1U && !s_clear_attempted) {
        s_clear_attempted = true;
        s_clear_status    = (uint32_t)sle_remove_all_pairs();
    }
#endif
    if (ssaps_register_server(&uuid, &s_peer.server_id) != ERRCODE_SUCC ||
        ssaps_add_service_sync(s_peer.server_id, &uuid, true, &service) != ERRCODE_SUCC) {
        return false;
    }
    s_service_handle = service;
    return ssaps_add_property_sync(s_peer.server_id, service, &property, &s_peer.property) == ERRCODE_SUCC &&
           ssaps_add_descriptor(s_peer.server_id, service, s_peer.property, &descriptor) == ERRCODE_SUCC &&
           ssaps_set_info(s_peer.server_id, &mtu) == ERRCODE_SUCC;
}

/**
 * @brief 在获准唤醒后以已配置的本机 SLE 地址开启可连接广播。
 * @return SDK 接受完整广播配置和启动请求时为 true。
 * @note 角色任务调用；广播包含可供台架识别的项目名。
 */
static bool begin_announce(void)
{
    uint8_t announce_data[] = {
        2U, 0x01U, SLE_ANNOUNCE_LEVEL_NORMAL,
        2U, 0x02U, 0U};
    uint8_t scan_response[]  = {10U, 0x0BU, 'H', 'R', 'T', 'D', '-', 'J', '2', '3', '2'};
    sle_announce_data_t data = {
        .announce_data_len = sizeof(announce_data), .seek_rsp_data_len = sizeof(scan_response), .announce_data = announce_data, .seek_rsp_data = scan_response};
    sle_announce_param_t params = {
        .announce_handle = ANNOUNCE_ID, .announce_mode = SLE_ANNOUNCE_MODE_CONNECTABLE_SCANABLE, .announce_gt_role = SLE_ANNOUNCE_ROLE_T_CAN_NEGO, .announce_level = SLE_ANNOUNCE_LEVEL_NORMAL, .announce_interval_min = ADV_INTERVAL, .announce_interval_max = ADV_INTERVAL, .announce_channel_map = 7U, .announce_tx_power = 0, .conn_interval_min = 100U, .conn_interval_max = 100U, .conn_max_latency = 0U, .conn_supervision_timeout = 500U};

    ++s_adv_attempts;
    errcode_t status = sle_get_local_addr(&params.own_addr);
    if (status != ERRCODE_SUCC) {
        s_adv_fail_stage  = 1U;
        s_adv_last_status = (uint32_t)status;
        ++s_adv_fail;
        return false;
    }
    status = sle_set_announce_param(ANNOUNCE_ID, &params);
    if (status != ERRCODE_SUCC) {
        s_adv_fail_stage  = 2U;
        s_adv_last_status = (uint32_t)status;
        ++s_adv_fail;
        return false;
    }
    status = sle_set_announce_data(ANNOUNCE_ID, &data);
    if (status != ERRCODE_SUCC) {
        s_adv_fail_stage  = 3U;
        s_adv_last_status = (uint32_t)status;
        ++s_adv_fail;
        return false;
    }
    status = sle_start_announce(ANNOUNCE_ID);
    if (status != ERRCODE_SUCC) {
        s_adv_fail_stage  = 4U;
        s_adv_last_status = (uint32_t)status;
        ++s_adv_fail;
        return false;
    }
    ++s_adv_ok;
    s_adv_fail_stage  = 0U;
    s_adv_last_status = 0U;
    return true;
}

/**
 * @brief 请求开启或结束被动扫描，实际就绪由 SDK 回调确认。
 * @param[in] requested 是否许可扫描。
 * @note 先处理独立的停扫结果，避免通用事件队列满时长期等待已完成的停扫。
 */
static void update_scan(bool requested)
{
    if (s_scan_stop_event) {
        unsigned int saved = osal_irq_lock();
        s_scan_requested   = s_scan_stop_result != ERRCODE_SUCC;
        s_scan_stop_event  = false;
        osal_irq_restore(saved);
        s_scan_ready    = false;
        s_scan_stopping = false;
    }
    if (s_scan_stopping) {
        return;
    }

    if (requested && !s_scan_requested) {
        sle_seek_param_t params = {
            .seek_phys = SLE_SEEK_PHY_1M, .seek_type = {SLE_SEEK_PASSIVE}, .seek_interval = {SCAN_INTERVAL}, .seek_window = {SCAN_WINDOW}};

        s_scan_last_rc = (uint32_t)sle_set_seek_param(&params);
        if (s_scan_last_rc == ERRCODE_SUCC) {
            s_scan_last_rc = (uint32_t)sle_start_seek();
        }
        s_scan_requested = s_scan_last_rc == ERRCODE_SUCC;
    } else if (!requested && s_scan_requested) {
        s_scan_ready = false;
        if (sle_stop_seek() == ERRCODE_SUCC) {
            s_scan_requested = false;
            s_scan_stopping  = true;
        }
    } else {
        /* 请求保持时等待 SDK 更新扫描状态。 */
    }
}

/**
 * @brief 按窗口和握手设置本地能力。无安装对端时保持射频空闲。
 * @param[in] awake 本地 WAKE/READY 已建立。
 * @param[in] scan_window 当前时间落在允许的被动扫描窗内。
 * @return 当前可向 MCU 报告的真实方向能力位。
 */
uint8_t server_radio_update(bool awake, bool scan_window)
{
    bool allowed = awake && s_service_ready && h21e_fw_addr_configured(&s_hub);

    s_awake       = awake;
    s_scan_window = scan_window;
    s_allowed     = allowed;

    if (!allowed) {
        s_adv_retry_us = 0U;
    }

    uint64_t now = uapi_tcxo_get_us();
    bool retry   = s_adv_retry_us == 0U || now >= s_adv_retry_us;

    if (allowed && !s_connected && !s_advertising && retry) {
        update_scan(false);
        if (s_scan_requested) {
            s_adv_retry_us = now + 1000000U;
        } else if (!s_scan_stopping) {
            s_advertising  = begin_announce();
            s_adv_retry_us = s_advertising ? 0U : now + 1000000U;
        }
    } else if ((!allowed || s_connected) && s_advertising) {
        if (sle_stop_announce(ANNOUNCE_ID) == ERRCODE_SUCC) {
            s_advertising = false;
        }
        s_adv_retry_us = 0U;
    } else {
        /* 保持现有连接广播状态。 */
    }

    update_scan(allowed && scan_window);
    uint8_t available = allowed && scan_window && s_scan_ready ? SERVER_SCAN : 0U;

    if (allowed && s_connected && s_access != 0U && s_subscribed && s_supported_value != 0U) {
        available |= SERVER_RX;
        if (HRTD_J232_AIRTIME_BOUND_US != 0U) {
            available |= SERVER_TX;
        }
    }

    return available;
}

/**
 * @brief 判定协议栈服务初始化完成且当前没有需要维持的扫描或广告。
 * @return 可进行保连空闲等待时为 true，由角色任务读取本地状态。
 */
bool server_radio_can_sleep(void)
{
    return s_service_ready && !s_scan_window && !s_scan_requested &&
           !s_scan_stopping && !s_scan_ready && !s_advertising;
}

/**
 * @brief 读取当前广播与扫描诊断，供 H21E 控制记录回传 F407。
 * @param[out] out 非空快照。
 */
void server_radio_get_info(h21e_radio_info_t *out)
{
    if (out == NULL) {
        return;
    }

    uint8_t flags = 0U;
    if (s_awake) {
        flags |= H21E_RADIO_AWAKE;
    }
    if (s_allowed) {
        flags |= H21E_RADIO_ALLOWED;
    }
    if (s_advertising) {
        flags |= H21E_RADIO_ADVERTISING;
    }
    if (s_connected) {
        flags |= H21E_RADIO_CONNECTED;
    }
    if (s_service_ready) {
        flags |= H21E_RADIO_SERVICE_READY;
    }
    if (s_scan_requested) {
        flags |= H21E_RADIO_SCAN_REQUESTED;
    }
    if (s_scan_ready) {
        flags |= H21E_RADIO_SCAN_READY;
    }
    if (s_scan_window) {
        flags |= H21E_RADIO_SCAN_WINDOW;
    }

    out->flags             = flags;
    out->fail_stage        = s_adv_fail_stage;
    out->reserved          = 0U;
    out->attempts          = s_adv_attempts;
    out->ok                = s_adv_ok;
    out->fail              = s_adv_fail;
    out->last_status       = s_adv_last_status;
    out->write_calls       = s_write_calls;
    out->write_accepts     = s_write_accepts;
    out->write_last_status = s_write_last_status;
    out->pair_status       = s_pair_status;
    out->auth_status       = s_auth_status;
    out->property_handle   = s_peer.property;
    out->descriptor_handle = s_descriptor_handle;
    out->write_handle      = s_write_handle;
    out->write_length      = s_write_length;
    out->write_type        = s_write_type;
    out->access            = s_access != 0U ? 1U : 0U;
    out->subscribed        = s_subscribed ? 1U : 0U;
    out->auth_algo         = s_auth_algo;
    out->auth_bond         = s_auth_bond;
    out->auth_integrity    = s_auth_integrity;
    out->pair_events       = s_pair_events;
    out->auth_events       = s_auth_events;
    out->sec_status        = s_sec_status;
    out->clear_status      = s_clear_status;
    _Static_assert(sizeof(HRTD_J232_FW_VERSION) <= sizeof(out->build_id), "firmware version too long");
    memcpy(out->build_id, HRTD_J232_FW_VERSION, sizeof(HRTD_J232_FW_VERSION));
}

/**
 * @brief 以小端 32 位字段编码扫描诊断快照，供 USART6 抓包解析。
 * @param[out] report 非空输出记录，异步令牌为零。
 * @note 时间差以窗口开启为基准，使用有符号 32 位微秒。
 */
void server_radio_make_scan_diag(h21e_record_t *report)
{
    const uint32_t fields[] = {
        s_scan_ready_count, s_scan_last_rc, s_scan_reports, s_scan_hub_reports,
        s_scan_app_reports, s_scan_enqueued, s_scan_forwarded,
        s_scan_ready_window, s_scan_ready_offset, s_scan_rx_window, s_scan_rx_offset};

    report->type   = H21E_SCAN_DIAG;
    report->token  = 0U;
    report->length = sizeof(fields);
    for (size_t i = 0U; i < sizeof(fields) / sizeof(fields[0]); ++i) {
        for (size_t byte = 0U; byte < sizeof(fields[0]); ++byte) {
            report->payload[i * sizeof(fields[0]) + byte] = (uint8_t)(fields[i] >> (8U * byte));
        }
    }
}

/**
 * @brief 旧连接或未订阅时不暴露 SDK 提交函数。
 * @param[in] now_us 单调微秒。
 * @return 包含绑定连接、节点号及最坏发送时限预算。
 */
h21e_server_tx_t server_radio_tx(uint32_t now_us)
{
    h21e_server_tx_t tx = {
        .now_us = now_us, .worst_us = HRTD_J232_AIRTIME_BOUND_US, .node = s_identity.node, .install = server_radio_start};

    if (s_connected && s_subscribed && s_access != 0U && s_supported_value != 0U) {
        tx.sender = server_sdk_sender(&s_peer, s_supported_value);
    }

    return tx;
}

/**
 * @brief 验证汇集端物理地址并维护本轮重组和订阅标志。
 * @param[in,out] server Server 角色状态。
 * @param[in] event SDK 的连接变更事件。
 * @param[out] report 有断链状态时写入。
 * @return 是否产生断链报告。
 */
static bool handle_connection(h21e_server_t *server, const h21e_fw_event_t *event, h21e_record_t *report)
{
    if (!h21e_fw_addr_is(&s_hub, &event->address)) {
        if (event->status == SLE_ACB_STATE_CONNECTED) {
            (void)sle_disconnect_remote_device(&event->address);
        }

        return false;
    }

    if (event->status == SLE_ACB_STATE_CONNECTED && !s_connected) {
        s_peer.connection = event->connection;
        s_connected       = true;
        s_advertising     = false;
        s_subscribed      = false;
        s_supported_value = 0U;
        s_generation      = h21e_generation_next(s_generation);
        if (event->detail == SLE_PAIR_PAIRED) {
            s_access = (uint32_t)event->connection + 1U;
        }

        return false;
    }

    if (event->status != SLE_ACB_STATE_DISCONNECTED || event->connection != s_peer.connection) {
        return false;
    }

    s_connected       = false;
    s_subscribed      = false;
    s_supported_value = 0U;
    memset(&server->assembly, 0, sizeof(server->assembly));
    h21e_fw_link_report(report, false, (uint8_t)event->disconnect_reason, s_generation);
    return true;
}

/**
 * @brief 只有已验证链路和窗口的接收数据才进入通用或紧凑报文解析。
 * @param[in,out] server 角色任务独占的窗口和重组状态。
 * @param[out] report 已完整组装的异步报告。
 * @return 产生记录时为 true。
 */
bool server_radio_step(h21e_server_t *server, h21e_record_t *report)
{
    h21e_fw_event_t event = {0};

    if (!h21e_fw_event_take(&event)) {
        return false;
    }

    switch (event.kind) {
        case FW_SLE_ENABLED:
            if (event.status == ERRCODE_SUCC) {
                if (!register_service()) {
                    s_service_ready = false;
                } else {
                    sle_sec_params_t security = {
                        .io_capability = SLE_IO_CAPABILITY_NOINPUT_NOOUTPUT,
                        .pair_binding  = SLE_PAIRING_BINDING,
                        .defend_mitm   = SLE_PAIRING_NO_DEFEND_MITM,
                        .privacy       = SLE_PRIVACY_DISABLE};

                    s_sec_status = (uint32_t)sle_set_sec_param(&security);
                }
            }
            return false;
        case FW_SLE_DISCOVERED:
            s_service_ready = event.status == ERRCODE_SUCC;
            return false;
        case FW_SLE_DESCRIPTOR:
            if (event.status == ERRCODE_SUCC) {
                (void)ssaps_start_service(s_peer.server_id, s_service_handle);
            } else {
                s_service_ready = false;
            }
            return false;
        case FW_SLE_SCAN_READY:
            s_scan_last_rc   = (uint32_t)event.status;
            s_scan_ready     = s_scan_requested && event.status == ERRCODE_SUCC;
            s_scan_requested = s_scan_ready;
            if (s_scan_ready) {
                ++s_scan_ready_count;
                s_scan_ready_window = server->window_id;
                s_scan_ready_offset = event.now_us - server->opened;
            }
            return false;
        case FW_SLE_CONNECTION:
            return handle_connection(server, &event, report);
        case FW_SLE_MTU:
            if (s_connected && event.connection == s_peer.connection && event.status == ERRCODE_SUCC &&
                event.detail > HRTD_J232_SLE_VALUE_RESERVE) {
                s_supported_value = event.detail - HRTD_J232_SLE_VALUE_RESERVE;
            }
            return false;
        case FW_SLE_WRITE_DONE:
            if (s_connected && event.connection == s_peer.connection) {
                s_subscribed = (event.data[0] & 1U) != 0U;
                h21e_fw_link_report(report, s_subscribed, 0U, s_generation);
                return true;
            }
            return false;
        case FW_SLE_VALUE:
            return s_connected && event.connection == s_peer.connection &&
                   server_receive_value(server, event.now_us, event.data, event.length, report);
        case FW_SLE_BROADCAST:
            s_scan_rx_window = server->window_id;
            s_scan_rx_offset = event.now_us - server->opened;
            if (server_receive_compact(server, event.now_us, event.data, event.length, report)) {
                ++s_scan_forwarded;
                return true;
            }
            return server_receive_broadcast(server, event.now_us, event.data, event.length, report);
        default:
            return false;
    }
}
