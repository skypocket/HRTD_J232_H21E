/**
 * @file hd21e_server.h
 * @brief HD-21E 透传固件 Server 角色公开接口
 * @details 采集侧模组固件内部使用。模块负责 wake、窗口、被动扫描、连接保护和
 *          UART 透传；SDK 回调只投递事件，状态迁移在角色任务中串行执行。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版，按 H21E 分册第 9 节建立。
 */
#ifndef HD21E_SERVER_H
#define HD21E_SERVER_H

#include "server.h"
#include "h21e_link.h"
#include "hrtd_j232_status.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** @brief 单次发送给 MCU 的上报队列深度，取固定值避免动态内存。 */
enum {
    HD21E_SERVER_REPORT_DEPTH = 8U,
    HD21E_SERVER_TX_DEPTH     = 4U,
    HD21E_SERVER_STATUS_RING  = 4U
};

/** @brief 透传固件连接阶段，用于状态查询和状态迁移判断。 */
typedef enum {
    HD21E_STATE_BOOT       = 0,
    HD21E_STATE_IDLE       = 1,
    HD21E_STATE_CONNECTING = 2,
    HD21E_STATE_READY      = 3,
    HD21E_STATE_SLEEP      = 4
} hd21e_state_t;

/** @brief 接收来源，扫描广播与连接写共用推送入口。 */
typedef enum {
    HD21E_RX_SCAN = 0,
    HD21E_RX_SSAP = 1
} hd21e_rx_source_t;

/** @brief 写入模组窗口的请求，时间均相对收到本记录时的本地单调时刻。 */
typedef struct {
    uint32_t id;             /**< 窗口编号，必须大于上一次已接受编号。 */
    uint8_t flags;           /**< 扫描、连接接收、连接发送方向位。 */
    uint32_t open_after_us;  /**< 窗口开启相对时刻。 */
    uint32_t close_after_us; /**< 窗口关闭相对时刻，必须大于开启时刻。 */
} hd21e_window_t;

/** @brief 经连接发送到对端的业务消息视图。 */
typedef struct {
    uint16_t session;    /**< 业务会话号。 */
    uint8_t source;      /**< 源地址，模块侧固件固定为 0。 */
    uint8_t destination; /**< 目的地址，0xFF 表示广播。 */
    uint16_t message_id; /**< 逻辑消息编号。 */
    const uint8_t *data; /**< 业务消息正文。 */
    uint16_t length;     /**< 消息字节数，12 至 256。 */
} hd21e_msg_t;

/** @brief 从 SDK 回调提交的接收事件。 */
typedef struct {
    hd21e_rx_source_t source; /**< 扫描广播或连接写入。 */
    uint32_t generation;      /**< 连接代数；扫描事件为零。 */
    uint16_t connection;      /**< SDK 连接句柄，扫描事件为零。 */
    const uint8_t *data;      /**< SDK 值缓冲，回调返回后失效。 */
    uint16_t length;          /**< 实际值长度。 */
    uint64_t now_us;          /**< 收到本事件时的本地单调时间。 */
} hd21e_rx_t;

/**
 * @brief 模组外设与连接能力回调。
 * @details 模块内部不直接访问 SDK、GPIO 或 UART 寄存器；所有平台动作通过此表注入，
 *          便于在主机测试中使用替身，也便于后续替换 GPIO 和 SDK 版本。
 */
typedef struct {
    void *ctx;                                                                 /**< 原样传给各回调的上下文。 */
    h21e_server_tx_t (*link)(void *ctx, uint32_t now_us);                      /**< 当前可提交连接。 */
    uint8_t (*available)(void *ctx);                                           /**< 当前扫描/接收/发送能力位。 */
    bool (*wake_level)(void *ctx);                                             /**< WAKE 引脚当前电平。 */
    void (*set_ready)(void *ctx, bool ready);                                  /**< 驱动 READY 引脚。 */
    bool (*scan)(void *ctx, bool enable, uint64_t deadline_us);                /**< 可选扫描控制。 */
    bool (*radio_step)(void *ctx, h21e_server_t *core, h21e_record_t *report); /**< 推进 SDK 事件。 */
} hd21e_server_cfg_t;

/** @brief Server 角色状态，任务上下文独占。 */
typedef struct {
    hd21e_server_cfg_t cfg;                           /**< 平台回调。 */
    h21e_server_t core;                               /**< 窗口、重组和 UART 解析控制面。 */
    h21e_record_t reports[HD21E_SERVER_REPORT_DEPTH]; /**< 待送给 MCU 的上报。 */
    uint8_t report_head;                              /**< 最旧上报下标。 */
    uint8_t report_tail;                              /**< 下一写入下标。 */
    uint8_t report_count;                             /**< 当前上报数。 */
    struct {
        h21e_record_t record;    /**< 待提交的完整 DATA_TX 等记录。 */
        uint64_t deadline_us;    /**< 最晚提交时刻。 */
    } tx[HD21E_SERVER_TX_DEPTH]; /**< 待提交给链路的记录。 */
    uint8_t tx_head;             /**< 最旧待提交记录下标。 */
    uint8_t tx_tail;             /**< 下一写入下标。 */
    uint8_t tx_count;            /**< 待提交记录数。 */
    volatile bool wake_event;    /**< ISR 置位的唤醒事件。 */
    bool started;                /**< init/start 完成后置位。 */
    uint32_t generation;         /**< 最近接受的连接代数。 */
    uint8_t available;           /**< 最近一次 step 读取的平台能力位。 */
    uint32_t tx_queued;          /**< 已排队等待 SDK 的记录数。 */
    uint32_t tx_sent;            /**< 已报告成功的记录数。 */
    uint32_t tx_rejected;        /**< 本地拒绝或过期的记录数。 */
    uint32_t reports_dropped;    /**< 上报队列满导致的丢弃数。 */
    uint32_t rx_messages;        /**< 已重组的完整消息数。 */
} hd21e_server_t;

/** @brief 查询状态快照。 */
typedef struct {
    hd21e_state_t state;      /**< 当前阶段。 */
    uint32_t generation;      /**< 当前连接代数。 */
    uint32_t window_id;       /**< 最近窗口编号。 */
    uint8_t directions;       /**< 最近窗口方向。 */
    uint8_t available;        /**< 平台最近报告的能力位。 */
    bool ready;               /**< READY 是否已拉高。 */
    bool wake;                /**< WAKE 当前电平。 */
    bool window_active;       /**< 窗口是否仍有效。 */
    uint32_t tx_pending;      /**< 待提交记录数。 */
    uint32_t reports_queued;  /**< 待送给 MCU 的上报数。 */
    uint32_t tx_sent;         /**< 成功提交计数。 */
    uint32_t tx_rejected;     /**< 本地拒绝计数。 */
    uint32_t reports_dropped; /**< 丢弃计数。 */
} hd21e_server_status_t;

/**
 * @brief 绑定平台回调并初始化 Server 状态。
 * @param[out] ctx 角色对象。
 * @param[in] cfg 平台回调，ctx/link/available/wake_level/set_ready 必须有效。
 * @retval OK 已初始化，尚未开始运行。
 * @retval EINVAL 参数为空或关键回调缺失。
 * @note 不访问 SDK 和 GPIO，start() 之后才推进状态机。
 */
status_t hd21e_server_init(hd21e_server_t *ctx, const hd21e_server_cfg_t *cfg);

/**
 * @brief 启动角色状态机。
 * @param[in,out] ctx 已初始化对象。
 * @retval OK 已受理。
 * @retval EINVAL 未初始化或对象为空。
 * @note 不直接操作射频；SDK 启动和事件注册由平台适配层完成。
 */
status_t hd21e_server_start(hd21e_server_t *ctx);

/**
 * @brief 在 ISR 中记录 WAKE 断言事件，实际状态迁移留给 step()。
 * @param[in,out] ctx 已初始化对象。
 * @param[in] asserted WAKE 是否变为高电平。
 * @note 只写布尔量；不调用 UART、GPIO 或 SDK 接口。
 */
void hd21e_server_on_wake_isr(hd21e_server_t *ctx, bool asserted);

/**
 * @brief 接受一帧 WINDOW_SET 并生成 WINDOW_STATE 应答。
 * @param[in,out] ctx 已初始化对象。
 * @param[in] window 窗口请求。
 * @param[in] received_us 完整 UART 记录校验通过时的本地单调时间。
 * @retval OK 窗口已接受，应答已排队。
 * @retval EINVAL 窗口、方向或序号非法。
 * @retval EAGAIN 当前 WAKE 未生效，模组不接受窗口。
 * @note 该 API 生成的应答令牌取窗口编号；MCU 路径的请求令牌由 feed_uart 保留。
 */
status_t hd21e_server_set_window(hd21e_server_t *ctx, const hd21e_window_t *window,
                                 uint64_t received_us);

/**
 * @brief 请求在指定闭馆前启用被动扫描。
 * @param[in,out] ctx 已初始化对象。
 * @param[in] deadline_us 扫描许可的最晚本地时间。
 * @retval OK 平台已受理扫描请求。
 * @retval EUNSUP 平台未提供扫描控制。
 * @retval EBUSY 当前窗口或连接不允许扫描。
 * @note 扫描能力最终由 available() 报告，不能仅凭本函数返回 OK 认为已可接收。
 */
status_t hd21e_server_open_scan(hd21e_server_t *ctx, uint64_t deadline_us);

/**
 * @brief 提交一条经 MCU UART 收到的完整消息。
 * @param[in,out] ctx 已初始化对象。
 * @param[in] msg 消息视图，内容在返回前复制到内部记录。
 * @param[in] token MCU 原请求令牌，非零，终态通过 TX_RESULT 上报。
 * @param[in] deadline_us 最晚提交给 SDK 的本地时间。
 * @retval OK 已进入发送队列。
 * @retval EBUSY 发送队列已满或当前窗口不允许提交。
 * @retval EINVAL 消息、令牌或长度非法。
 * @note 调用返回后可复用 msg；实际提交和终态在 step() 中处理。
 */
status_t hd21e_server_send(hd21e_server_t *ctx, const hd21e_msg_t *msg,
                           uint32_t token, uint64_t deadline_us);

/**
 * @brief 推送 SDK 的扫描结果或 SSAP 写入事件。
 * @param[in,out] ctx 已初始化对象。
 * @param[in] rx SDK 回调借用的数据副本。
 * @retval OK 已处理并排队；不一定产生完整消息。
 * @retval EAGAIN 事件代数过旧或暂未具备接收窗口。
 * @retval EINVAL 参数非法或内容格式错误。
 * @note 必须由事件泵串行调用；SDK 数据在返回后可被释放。
 */
status_t hd21e_server_push_rx(hd21e_server_t *ctx, const hd21e_rx_t *rx);

/**
 * @brief 核对角色事务已结束，允许板级运行任务继续检查休眠条件。
 * @param[in,out] ctx 已初始化对象。
 * @param[in] now_us 当前本地时间。
 * @retval OK WAKE 和 READY 已低，且角色队列、窗口及扫描均已结束。
 * @retval EBUSY WAKE 或 READY 仍有效、队列未排空、窗口未结束或扫描未停。
 * @note 板级任务还须检查 UART DMA 和待处理事件，并在撤票前复查 WAKE。
 */
status_t hd21e_server_try_sleep(hd21e_server_t *ctx, uint64_t now_us);

/**
 * @brief 推进 WAKE/READY 状态、窗口、发送队列和平台事件。
 * @param[in,out] ctx 对象。
 * @param[in] now_us 当前本地单调时间。
 * @param[in] budget 本次最多处理的上报和发送项数，必须大于零。
 * @return 下一次需要调用的本地期限；无已知期限时返回 UINT64_MAX。
 * @note 任务上下文调用；SDK 回调和 GPIO ISR 不能直接调用。
 */
uint64_t hd21e_server_step(hd21e_server_t *ctx, uint64_t now_us, unsigned budget);

/**
 * @brief 读取状态快照。
 * @param[in] ctx 对象。
 * @param[out] out 状态，失败时保持不变。
 */
void hd21e_server_get_status(const hd21e_server_t *ctx, hd21e_server_status_t *out);

/**
 * @brief 向 UART 解析器喂入一个字节，完成记录校验后排队应答。
 * @param[in,out] ctx 对象。
 * @param[in] byte UART DMA 字节。
 * @param[in] now_us 完整记录处理时刻。
 * @retval OK 已处理或尚未闭合。
 * @retval EAGAIN BOOT 之前或当前不接收命令。
 * @retval EINVAL 记录格式、类型或长度无效。
 * @note 仅在 READY/任务上下文调用；同一解析状态只能单线程访问。
 */
status_t hd21e_server_feed_uart(hd21e_server_t *ctx, uint8_t byte, uint64_t now_us);

/**
 * @brief 标记 UART 字节流出现缺口，丢弃当前半帧。
 * @param[in,out] ctx 对象。
 */
void hd21e_server_uart_gap(hd21e_server_t *ctx);

/**
 * @brief 取出一条完整上报，供平台送入 UART 发送队列。
 * @param[in,out] ctx 对象。
 * @param[out] out 上报记录，失败时保持不变。
 * @retval OK 已取出一条。
 * @retval EAGAIN 没有待发送上报。
 * @retval EINVAL 参数为空。
 * @note 平台取走后必须复制或尽快编码，队列槽位可立即复用。
 */
status_t hd21e_server_take_report(hd21e_server_t *ctx, h21e_record_t *out);

#endif
