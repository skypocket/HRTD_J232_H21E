/**
 * @file hd21e.h
 * @brief F407 侧 HD-21E 透传设备适配
 * @details 把 MCU 的 H21E UART 控制记录包装成 radio_ops_t。设备输入业务消息，
 *          驱动按请求元数据补会话、地址和逻辑消息号并转成 DATA_TX UART 记录；接收把 DATA_RX、
 *          COMPACT_RX、TX_RESULT 等记录改成无线事件。底层 UART 和 GPIO 经回调注入。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版，按 H21E 分册第 3、4、9 节建立。
 */
#ifndef HD21E_H
#define HD21E_H

#include "device/radio.h"
#include "h21e_wire.h"
#include "j232_identity.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { HD21E_READY_SCAN = 1U };

/** @brief 设备平台回调，所有访问都经此表进入板级 UART/GPIO。 */
typedef struct {
    void *ctx;                                                             /**< 原样传给各回调的板级上下文。 */
    bool (*send)(void *ctx, const uint8_t *frame, size_t length);          /**< 发送 H21E UART 裸帧。 */
    size_t (*read)(void *ctx, uint8_t *bytes, size_t capacity, bool *gap); /**< 取 UART 字节。 */
    void (*wake)(void *ctx, bool asserted);                                /**< 驱动 WAKE。 */
    bool (*ready)(void *ctx);                                              /**< 读取 READY。 */
    void (*reset)(void *ctx, bool asserted);                               /**< 驱动低有效 NRST。 */
    uint64_t (*now_us)(void *ctx);                                         /**< 本地单调微秒。 */
    void (*delay_us)(void *ctx, uint32_t us);                              /**< 初始化期间短延时。 */
} hd21e_io_t;

/** @brief 设备实例配置。 */
typedef struct {
    hd21e_io_t io;            /**< 板级 UART/GPIO 回调。 */
    j232_identity_t identity; /**< 本次上电锁定的安装参数。 */
    uint16_t session;         /**< 本机业务会话号，非零。 */
    uint32_t scan_lead_us;    /**< 模组提前准备扫描，主控仍使用原始窗口。 */
    uint32_t scan_drain_us;   /**< 仅收扫描窗预留的模块到主控传输时间，0 表示不预留。 */
    uint32_t boot_timeout_us; /**< 保留字段；当前 F407 初始化不等待 BOOT。 */
} hd21e_config_t;

/** 只读诊断。协议分项按收到的记录分类，超时快照保留最近一次。 */
typedef struct {
    uint32_t boot, window, info, compact, oversize, unknown, identity;
    uint32_t last_type, last_length, last_value;
    uint32_t scan_ok, scan_short, scan_late, scan_changed, scan_not_ready, scan_early, scan_max_us;
    uint32_t first_read, first_other, miss_opcode, send_retries, offer_retries;
    uint32_t matched, stray, peak_us, read_miss, other_miss;
    uint32_t last_matched_token, duplicate_result, late_result;
    uint32_t rechecks, recheck_hits, retry_token, retry_elapsed_us, receipt_elapsed_us;
    uint32_t notices, notice_miss, query_miss, notice_retries;
    uint32_t miss_length, miss_token, miss_margin, miss_changed, discarded;
} hd21e_diag_t;

/** @brief 设备运行状态，供调试器和无线工作单元观察。 */
typedef struct {
    hd21e_diag_t diag;
    uint64_t tx_first_us;
    uint32_t tx_margin;
    radio_tx_policy_t tx_policy;
    bool installed;
    uint64_t install_retry;
    bool boot_seen;                          /**< 收到兼容的 BOOT 报告。 */
    bool window_requested;                   /**< 已受理窗口、尚未完成。 */
    bool window_sent;                        /**< WINDOW_SET 已成功写入串口。 */
    bool window_accepted;                    /**< 收到 WINDOW_STATE 受理或开启报告。 */
    bool window_active;                      /**< 当前时间落在窗口内且模组已受理。 */
    bool wake_high;                          /**< WAKE 当前输出。 */
    bool tx_pending;                         /**< 已受理一条 DATA_TX。 */
    bool tx_sent;                            /**< 当前发送已写入串口，等待 TX_RESULT。 */
    uint32_t window_id;                      /**< 当前递增窗口编号。 */
    uint32_t generation;                     /**< 当前设备代数，用于给事件打标记。 */
    uint32_t window_token;                   /**< 当前窗口令牌。 */
    uint64_t window_start_us;                /**< 窗口起点。 */
    uint64_t window_end_us;                  /**< 窗口终点。 */
    uint64_t window_retry_us;                /**< 未收到窗口确认时允许重发的时刻。 */
    bool window_retried;                     /**< 每个逻辑窗口最多补发一次。 */
    uint8_t window_flags;                    /**< WINDOW_SET 方向位。 */
    uint8_t window_ready;                    /**< 模组最近确认可用且本窗请求过的方向位。 */
    uint8_t tx_message[H21E_BUSINESS_MAX];   /**< 待发业务消息正文。 */
    uint16_t tx_length;                      /**< 业务消息长度。 */
    uint16_t tx_next_message_id;             /**< 下一条 DATA_TX 的逻辑消息号。 */
    uint16_t tx_session;                     /**< 当前发送使用的会话号。 */
    uint16_t tx_message_id;                  /**< 当前发送使用的逻辑消息号。 */
    uint8_t tx_source;                       /**< 当前发送源节点地址。 */
    uint8_t tx_destination;                  /**< 当前发送目的节点地址。 */
    uint32_t tx_token;                       /**< 当前发送令牌。 */
    uint32_t tx_generation;                  /**< 当前发送代数。 */
    io_due_t tx_due;                         /**< 发送期限。 */
    h21e_uart_rx_t uart;                     /**< UART 解析状态。 */
    radio_event_t events[RADIO_EVENT_DEPTH]; /**< 事件队列。 */
    uint8_t event_head;                      /**< 最旧事件。 */
    uint8_t event_tail;                      /**< 下一写入位置。 */
    uint8_t event_count;                     /**< 当前事件数。 */
    radio_phy_t phy;                         /**< 名义 PHY。 */
    bool phy_valid;                          /**< 是否已经配置过。 */
    radio_power_policy_t policy;             /**< 电源策略记录。 */
    uint32_t boot_count;                     /**< 收到 BOOT 次数。 */
    uint32_t link_up_count;                  /**< LINK_STATE 报告在线次数。 */
    bool link_up;                            /**< 模组最近一次 LINK_STATE 报告的建链状态。 */
    uint32_t wake_count;                     /**< WAKE 拉高次数。 */
    uint64_t tx_retry_us; /**< 下次可重送的最早时刻。 */
    uint32_t tx_first_window;
    uint8_t tx_retries_left;
    uint32_t tx_no_result; /**< 已写串口但等待回执超时。 */
    uint32_t tx_not_sent;  /**< 截止时尚未发给模组。 */
    uint32_t tx_rejected;  /**< 模组明确拒绝整帧。 */
    uint32_t tx_partial;   /**< 模组仅提交部分分片。 */
    uint32_t tx_errors;                      /**< 发送失败或超时次数。 */
    uint32_t rx_overruns;                    /**< 模组报告接收溢出次数。 */
    uint32_t protocol_errors;                /**< 非法或未知记录次数。 */
    bool srv_radio_seen;                     /**< 已收到 Server 广播诊断记录。 */
    h21e_radio_info_t srv_radio;             /**< 最近一次 Server 广播诊断。 */
} hd21e_data_t;

/**
 * @brief 绑定 H21E 设备实例。
 * @param[in,out] dev 无线设备对象。
 * @param[in] config 平台回调与节点地址。
 * @param[in,out] data 驱动运行数据，绑定后清零。
 * @retval OK 已绑定。
 * @retval EINVAL 回调不完整、节点号或配置非法。
 * @note 不访问 UART 和 GPIO；radio_init() 才执行复位，BOOT 由后续 step 异步接收。
 */
status_t hd21e_bind(radio_dev_t *dev, const hd21e_config_t *config, hd21e_data_t *data);

#endif
