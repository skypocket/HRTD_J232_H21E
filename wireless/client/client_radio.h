/**
 * @file client_radio.h
 * @brief HiSpark Client 的 SLE 会话执行层
 * @details SDK 回调先入事件队列，公共角色任务处理配对、查找和三路路由。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#ifndef CLIENT_RADIO_H
#define CLIENT_RADIO_H

#include "client.h"

/**
 * @brief 注册 Hi2821E SLE 回调并启动协议栈。
 * @return SDK 注册和启动都已受理为 true。
 * @note 上电后从唯一角色任务调用一次。
 */
bool client_radio_start(void);
uint16_t client_radio_group(void);
uint16_t client_radio_device(uint8_t node);
bool client_radio_select(uint16_t group);

/**
 * @brief 消费一个 SDK 事件，按需要产生 LINK_STATE 或 DATA_RX。
 * @param[in,out] client 角色任务独占的三条连接及路由状态。
 * @param[out] report 需要立即交付的 UART 报告。
 * @return 已生成一条待发送报告时为 true。
 */
bool client_radio_step(h21e_client_t *client, h21e_record_t *report);

/**
 * @brief 在窗口截止前以不可连接广告发送一条紧凑业务帧。
 * @param[in] record 非空紧凑广播记录；内容需已按设计格式封装和鉴权。
 * @param[in] until_us 广播窗口终点，TCXO 本地微秒。
 * @return SDK 已接受广播配置与启动为 true；尚有在途广播或期限不足时为 false。
 */
bool client_radio_compact_send(const h21e_record_t *record, uint64_t until_us);

/**
 * @brief 到达发送预算后向 SDK 提交停止广播。
 * @param[in] now_us TCXO 本地单调微秒。
 * @note 即使串口输出背压也须由角色任务推进，停止失败时下一轮重试。
 */
void client_radio_compact_poll(uint64_t now_us);

/** @brief Client SLE 扫描、连接、配对、发现和订阅的只读诊断快照。 */
typedef struct {
    bool sdk_enabled;                 /**< SLE 协议栈使能成功。 */
    bool seeking;                     /**< 当前正在扫描。 */
    uint8_t connecting;               /**< 正在连接的节点号 1..3；0 表示没有。 */
    uint8_t connected_mask;           /**< 物理已连接节点位图，bit0 为节点 A。 */
    uint8_t online_mask;              /**< 完成订阅并进入路由的节点位图。 */
    uint32_t enable_status;           /**< 最近一次使能回调状态。 */
    uint32_t scan_requests;           /**< 发起扫描次数。 */
    uint32_t scan_request_ok;         /**< SDK 接受扫描次数。 */
    uint32_t scan_request_fail;       /**< SDK 拒绝扫描次数。 */
    uint32_t scan_results;            /**< SDK 扫描结果总数。 */
    uint32_t scan_matches;            /**< 命中安装地址的扫描结果数。 */
    uint32_t scan_stops;              /**< 扫描停止回调次数。 */
    uint32_t scan_stop_ok;            /**< 扫描停止成功次数。 */
    uint32_t scan_stop_fail;          /**< 扫描停止失败次数。 */
    uint32_t scan_last_status;        /**< 最近扫描接口状态。 */
    uint32_t connect_requests;        /**< 发起连接次数。 */
    uint32_t connect_request_ok;      /**< SDK 接受连接次数。 */
    uint32_t connect_request_fail;    /**< SDK 拒绝连接次数。 */
    uint32_t connect_last_status;     /**< 最近连接接口状态。 */
    uint32_t connected_events;        /**< 连接建立回调次数。 */
    uint32_t disconnected_events;     /**< 断链回调次数。 */
    uint32_t pair_requests;           /**< 在 SLE_PAIR_NONE 状态提交配对的次数。 */
    uint32_t pair_request_status;     /**< 最近一次配对请求的 SDK 同步返回码。 */
    uint32_t pair_callback_status;    /**< 最近一次配对完成回调的 SDK 状态。 */
    uint32_t pair_clear_status;       /**< 台架重配对包的定向清理返回码。 */
    bool pair_clear_attempted;        /**< 本次上电已执行定向清理。 */
    uint32_t disconnect_reason;       /**< 最近一次匹配节点的 SDK 断链原因。 */
    uint8_t connected_pair_state;     /**< 最近一次建链回调携带的配对状态。 */
    uint32_t pair_ok;                 /**< 配对成功次数。 */
    uint32_t pair_fail;               /**< 配对失败次数。 */
    uint32_t mtu_ok;                  /**< MTU 交换成功次数。 */
    uint32_t mtu_fail;                /**< MTU 交换失败次数。 */
    uint32_t ssap_client_status;      /**< SLE 启用后注册 SSAP 客户端的返回码。 */
    uint32_t ssap_callback_status;    /**< SLE 启用后注册 SSAP 回调的返回码。 */
    uint32_t security_status;         /**< SLE 启用后设置安全参数的返回码。 */
    uint32_t mtu_requests;            /**< 已发起的 SSAP 交换请求数。 */
    uint32_t mtu_request_status;      /**< 最近一次 MTU 请求的同步返回码。 */
    uint32_t mtu_callback_status;     /**< 最近一次 MTU 回调原始的 SDK 状态码。 */
    uint16_t mtu_callback_size;       /**< 最近一次 MTU 回调的字节数，无参数时为零。 */
    uint32_t write_requests;          /**< 已发起的 CCC 写请求数。 */
    uint32_t write_request_status;    /**< 最近一次 CCC 写请求的同步返回码。 */
    uint32_t write_callback_status;   /**< 最近一次写回调的原始 SDK 状态码。 */
    uint16_t write_callback_handle;   /**< 最近一次写回调报告的句柄。 */
    uint8_t write_callback_type;      /**< 最近一次写回调报告的类型。 */
    uint8_t ssap_client_id;           /**< SDK 已分配的 SSAP 客户端 ID。 */
    uint8_t mtu_callback_client_id;   /**< 最近一次 MTU 回调报告的客户 ID。 */
    uint32_t property_events;         /**< 发现目标通知属性的次数。 */
    uint32_t discover_ok;             /**< 属性发现成功次数。 */
    uint32_t discover_fail;           /**< 属性发现失败次数。 */
    uint32_t subscribe_ok;            /**< 通知订阅成功次数。 */
    uint32_t subscribe_fail;          /**< 通知订阅失败次数。 */
    uint32_t value_events;            /**< 收到通知值次数。 */
    uint32_t event_count;             /**< 已处理的 SDK 事件数。 */
    uint32_t event_dropped;           /**< SDK 事件队列丢弃数。 */
    uint32_t last_event_kind;         /**< 最近事件类型。 */
    uint32_t last_event_status;       /**< 最近事件状态。 */
    uint32_t compact_attempts;        /**< 进入紧凑广播提交函数的次数。 */
    uint32_t compact_stage;           /**< 最近提交阶段，1 忙或参数非法，2 配置，3 数据，4 超时，5 启动。 */
    uint32_t compact_param_rc;        /**< 最近一次广播参数接口返回码。 */
    uint32_t compact_data_rc;         /**< 最近一次广播数据接口返回码。 */
    uint32_t compact_start_rc;        /**< 最近一次启动广播接口返回码。 */
    uint32_t compact_stop_rc;         /**< 最近一次停止广播接口返回码。 */
    uint32_t compact_started;         /**< 广播启动回调次数。 */
    uint32_t compact_start_event_rc;  /**< 最近一次广播启动回调状态。 */
    uint32_t compact_start_offset_us; /**< 启动回调相对广播子窗截止的提前量，逾期为零。 */
} client_radio_diag_t;

/**
 * @brief 读取 Client SLE 扫描/连接诊断快照。
 * @param[out] out 非空输出。
 * @note 由角色任务串行修改；调用者只读复制。
 */
void client_radio_get_diag(client_radio_diag_t *out);

#endif
