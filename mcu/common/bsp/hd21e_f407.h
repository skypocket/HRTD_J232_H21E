/**
 * @file hd21e_f407.h
 * @brief 采集端板级 HD-21E 设备绑定
 * @details 将业务串口 DMA、WAKE/READY/NRST 引脚和 HAL 毫秒时基装配到 hd21e 驱动。
 *          本文件不启动业务收发；无线工作单元通过 radio_registry 选择设备。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#ifndef HD21E_F407_H
#define HD21E_F407_H

#include "device/radio.h"
#include "h21e_wire.h"
#include "hd21e.h"

/** @brief 从无线主循环读取诊断快照。 */
hd21e_diag_t hd21e_f407_diag(void);
/** @brief 扫描窗结束前 5 ms 保持主循环运行，避免末帧滞留到下一次 SysTick。 */
bool hd21e_f407_scan_draining(uint64_t now_us);

/**
 * @brief 启动 业务串口 接收并注册 H21E 无线设备实例。
 * @retval OK 设备已绑定，radio_io_select() 可继续初始化。
 * @retval EIO 业务串口 DMA 启动失败。
 * @retval EINVAL 设备配置装配失败。
 * @note 此函数不等待模组 BOOT、不阻塞主循环；radio_init() 也只复位后立即返回，
 *       BOOT 由主循环中的 hd21e_step() 持续接收。
 */
status_t hd21e_f407_bind(void);

/**
 * @brief 取得板级唯一 H21E 设备对象。
 * @return 设备指针；未绑定前仍返回静态对象，但 ready 为 false。
 */
radio_dev_t *hd21e_f407_device(void);

/**
 * @brief 返回 业务串口 上最近报告的 SLE 链路状态。
 * @return 模组已报告建链且尚未报告断链或重启时为 true。
 * @note 应用主循环在无线服务之后查询；无需发起 UART 请求。
 */
bool hd21e_f407_link_up(void);

/** @brief 主控侧 H21E 驱动与窗口/发送状态快照，供调试 Shell 和调试器读取。 */
typedef struct {
    bool boot_seen;              /**< 已收到当前 Server 的 BOOT。 */
    bool link_up;                /**< H21E LINK_STATE 报告的 SLE 链路状态。 */
    bool wake_high;              /**< 当前 WAKE 输出。 */
    bool window_requested;       /**< 已申请窗口但尚未结束。 */
    bool window_sent;            /**< WINDOW_SET 已写入 UART。 */
    bool window_accepted;        /**< 已收到窗口受理。 */
    bool window_active;          /**< 当前处于已受理的活动窗口。 */
    bool tx_pending;             /**< 有一条业务发送待提交。 */
    bool tx_sent;                /**< 业务发送已写入 UART，等待 TX_RESULT。 */
    bool phy_valid;              /**< 驱动已保存 PHY 配置。 */
    uint32_t boot_count;         /**< 收到的 BOOT 次数。 */
    uint32_t link_up_count;      /**< 建链通知次数。 */
    uint32_t wake_count;         /**< WAKE 拉高次数。 */
    uint32_t window_id;          /**< 当前窗口编号。 */
    uint32_t window_token;       /**< 当前窗口令牌。 */
    uint64_t window_start_us;    /**< 窗口起点，TIM2 本地微秒。 */
    uint64_t window_end_us;      /**< 窗口终点，TIM2 本地微秒。 */
    uint8_t window_flags;        /**< 窗口申请方向位。 */
    uint8_t window_ready;        /**< 模组确认可用的方向位。 */
    uint32_t generation;         /**< 驱动当前代数。 */
    uint32_t tx_token;           /**< 当前业务发送令牌。 */
    uint8_t tx_source;           /**< 当前业务源节点。 */
    uint8_t tx_destination;      /**< 当前业务目的节点。 */
    uint16_t tx_session;         /**< 当前业务会话号。 */
    uint16_t tx_message_id;      /**< 当前业务消息号。 */
    uint16_t tx_length;          /**< 当前业务正文长度。 */
    uint32_t tx_retries;
    uint32_t tx_no_result;
    uint32_t tx_not_sent;
    uint32_t tx_rejected;
    uint32_t tx_partial;
    uint32_t tx_errors;          /**< 发送失败或超时次数。 */
    uint32_t rx_overruns;        /**< 模组接收溢出次数。 */
    uint32_t protocol_errors;    /**< 非法或未知记录次数。 */
    uint32_t uart_length;        /**< UART 解析器当前缓存字节数。 */
    uint8_t event_count;         /**< 驱动待取事件数。 */
    bool srv_radio_seen;         /**< 已收到 Server 广播诊断。 */
    h21e_radio_info_t srv_radio; /**< 最近一次 Server 广播诊断。 */
} hd21e_f407_status_t;

/**
 * @brief 读取 主控侧 H21E 驱动和窗口/发送状态快照。
 * @param[out] out 非空输出；未绑定时全零。
 * @note 主循环串行读取；不会修改驱动状态或触发 UART 操作。
 */
void hd21e_f407_get_status(hd21e_f407_status_t *out);

#endif
