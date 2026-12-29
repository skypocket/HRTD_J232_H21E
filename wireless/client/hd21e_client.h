/**
 * @file hd21e_client.h
 * @brief HD-21E 透传固件 Client 角色公开接口
 * @details 汇集侧常醒角色维持一主三从连接，按 PPS 调度广播计划和单台命令。
 *          SDK 回调只投递事件；路由、窗口和队列在角色任务中串行推进。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版，按 H21E 分册第 10 节建立。
 */
#ifndef HD21E_CLIENT_H
#define HD21E_CLIENT_H

#include "client.h"
#include "hd21e_pps.h"
#include "h21e_link.h"
#include "hrtd_j232_status.h"
#include "hrtd_j232_timing.h"

#include <stdbool.h>
#include <stdint.h>

/** @brief 单节点队列和广播队列的固定深度。 */
enum {
    HD21E_CLIENT_PEER_DEPTH   = 3U,
    HD21E_CLIENT_TX_DEPTH     = 2U,
    HD21E_CLIENT_REPORT_DEPTH = 8U
};

/** @brief Client 角色公开的节点状态。 */
typedef struct {
    uint8_t node_id;     /**< 业务节点地址 1 至 3。 */
    uint16_t connection; /**< SDK 连接句柄，未知为零。 */
    uint32_t generation; /**< 连接代数。 */
    uint16_t property;   /**< 对端写属性句柄，未知为零。 */
    uint16_t max_value;  /**< 当前协商的有效值长度。 */
    bool subscribed;     /**< 通知订阅是否完成。 */
    bool online;         /**< 连接和订阅均已就绪。 */
    uint32_t queued;     /**< 该节点本地待发记录数。 */
    uint32_t last_round; /**< 最近通过业务轮次，未知为零。 */
} hd21e_peer_t;

/** @brief 发送给 Client 的业务消息视图。 */
typedef struct {
    uint16_t session;    /**< 业务会话号。 */
    uint8_t source;      /**< 源地址，Client 发送时通常为 0。 */
    uint8_t destination; /**< 目的节点地址或 0xFF 组目标。 */
    uint16_t message_id; /**< 逻辑消息编号。 */
    const uint8_t *data; /**< 业务消息正文。 */
    uint16_t length;     /**< 消息长度，28 至 256 字节。 */
} hd21e_msg_t;

/** @brief 从指定连接收到的数据事件。 */
typedef struct {
    uint8_t node;        /**< 绑定的业务节点地址 1 至 3。 */
    uint32_t generation; /**< 连接代数。 */
    uint32_t now_us;     /**< 事件到达的本地时间。 */
    const uint8_t *data; /**< SDK 通知值，回调返回后失效。 */
    uint16_t length;     /**< 通知值长度。 */
} hd21e_rx_t;

/** @brief 平台回调。 */
typedef struct {
    void *ctx;                                                                  /**< 原样传给 radio_step 的上下文。 */
    bool (*radio_step)(void *ctx, h21e_client_t *route, h21e_record_t *report); /**< 推进 SDK 事件。 */
    hd21e_pps_t *pps;                                                           /**< 可空；借用已初始化实例，和 UART 在同一任务操作。 */
    bool (*compact_send)(const h21e_record_t *record, uint64_t until_us);       /**< 可空；提交紧凑广播，截止时间为 TCXO 微秒。 */
} hd21e_client_cfg_t;

/** @brief 待发送记录与截止时刻。 */
typedef struct {
    h21e_record_t record; /**< 已编码 DATA_TX 记录。 */
    uint64_t deadline_us; /**< 最晚提交时间。 */
} hd21e_client_tx_t;

/** @brief Client 角色运行状态。 */
typedef struct {
    hd21e_client_cfg_t cfg;                                                    /**< 平台回调。 */
    h21e_client_t route;                                                       /**< 连接路由、重组和 UART 解析状态。 */
    hd21e_client_tx_t peer_tx[HD21E_CLIENT_PEER_DEPTH][HD21E_CLIENT_TX_DEPTH]; /**< 每节点独立队列。 */
    uint8_t peer_head[HD21E_CLIENT_PEER_DEPTH];                                /**< 节点队首。 */
    uint8_t peer_count[HD21E_CLIENT_PEER_DEPTH];                               /**< 节点队列占用。 */
    hd21e_client_tx_t group_tx[HD21E_CLIENT_TX_DEPTH];                         /**< 广播队列。 */
    uint8_t group_head;                                                        /**< 广播队首。 */
    uint8_t group_count;                                                       /**< 广播队列占用。 */
    h21e_record_t reports[HD21E_CLIENT_REPORT_DEPTH];                          /**< 待送 UART 的上报。 */
    uint8_t report_head;                                                       /**< 最旧上报。 */
    uint8_t report_tail;                                                       /**< 下一上报写入位置。 */
    uint8_t report_count;                                                      /**< 当前上报数。 */
    bool started;                                                              /**< 是否已开始运行。 */
    uint32_t next_token;                                                       /**< 下一个非零业务发送令牌。 */
    uint32_t tx_queued;                                                        /**< 已排队数。 */
    uint32_t tx_sent;                                                          /**< 已提交数。 */
    uint32_t tx_rejected;                                                      /**< 拒绝数。 */
    uint64_t transfer_until;                                                   /**< 汇集侧单节点维护许可的本地失效微秒。 */
    uint32_t transfer_id;                                                      /**< 非零上传或升级任务号。 */
    uint16_t transfer_session;                                                 /**< 绑定上位机会话。 */
    uint8_t transfer_node;                                                     /**< 当前独占传输的节点。 */
    uint32_t reports_dropped;                                                  /**< 上报丢弃数。 */
} hd21e_client_t;

/**
 * @brief 初始化 Client 角色对象。
 * @param[out] ctx 目标对象。
 * @param[in] cfg 平台回调，可为空；为空时 tick 只处理队列和本地状态。
 * @retval OK 已初始化。
 * @retval EINVAL 对象为空。
 * @note route.peers 的连接状态由平台在 radio_step 中通过 client_set_peer() 填充。
 */
status_t hd21e_client_init(hd21e_client_t *ctx, const hd21e_client_cfg_t *cfg);

/**
 * @brief 标记角色开始运行。
 * @param[in,out] ctx 对象。
 * @return OK 或 EINVAL。
 * @note 不直接发起连接；SDK 扫描由平台适配层负责。
 */
status_t hd21e_client_start(hd21e_client_t *ctx);

/**
 * @brief 查询节点连接状态。
 * @param[in] ctx 对象。
 * @param[in] node_id 节点地址 1 至 3。
 * @param[out] out 状态快照。
 * @retval OK 已返回，online 表示当前是否可用。
 * @retval EINVAL 参数非法。
 * @retval EAGAIN 节点未就绪。
 */
status_t hd21e_client_peer_get(const hd21e_client_t *ctx, uint8_t node_id,
                               hd21e_peer_t *out);

/**
 * @brief 向指定节点提交一条消息。
 * @param[in,out] ctx 对象。
 * @param[in] node_id 目的节点 1 至 3。
 * @param[in] msg 业务消息。
 * @param[in] deadline_us 最晚提交给 SDK 的时间。
 * @retval OK 已进入该节点队列。
 * @retval EBUSY 该节点队列已满。
 * @retval EINVAL 消息、节点或长度非法。
 * @retval EAGAIN 节点当前不在线。
 * @note 只影响该节点的队列；单台拥塞不会阻塞其它连接。
 */
status_t hd21e_client_submit_one(hd21e_client_t *ctx, uint8_t node_id,
                                 const hd21e_msg_t *msg, uint64_t deadline_us);

/**
 * @brief 提交一条组广播消息。
 * @param[in,out] ctx 对象。
 * @param[in] mask 目标节点掩码，位 0 至 2 对应 A 至 C。
 * @param[in] msg 业务消息，目的地址必须为 0xFF 或由本函数覆盖。
 * @param[in] deadline_us 最晚提交时间。
 * @retval OK 已进入广播队列。
 * @retval EBUSY 广播队列已满。
 * @retval EINVAL 消息或掩码非法。
 * @note 广播发送时点由 tick() 按 PPS 窗口决定。
 */
status_t hd21e_client_submit_group(hd21e_client_t *ctx, uint8_t mask,
                                   const hd21e_msg_t *msg, uint64_t deadline_us);

/**
 * @brief 推送节点通知或接收值。
 * @param[in,out] ctx 对象。
 * @param[in] rx 节点、代数和通知值。
 * @return OK 已产生完整 DATA_RX 并排队；EAGAIN 未收齐或代数过期；EINVAL 参数非法。
 * @note 由事件泵串行调用；SDK 缓冲返回后即可释放。
 */
status_t hd21e_client_push_rx(hd21e_client_t *ctx, const hd21e_rx_t *rx);

/**
 * @brief 按 PPS 时隙推进广播、单播和平台事件。
 * @param[in,out] ctx 对象。
 * @param[in] epoch 当前 PPS 观测；相位或秒号无效时只回收事件和过期项。
 * @param[in] now_us 当前本地时间。
 * @param[in] budget 本次最多提交和处理的项数。
 * @return 下一次需要调用的期限；无期限返回 UINT64_MAX。
 */
uint64_t hd21e_client_tick(hd21e_client_t *ctx, const timing_epoch_t *epoch,
                           uint64_t now_us, unsigned budget);

/**
 * @brief 向 UART 解析器喂入字节，分发 DATA_TX 和 PPS 控制请求。
 * @param[in,out] ctx 非空角色对象，限角色任务调用。
 * @param[in] byte 当前输入字节，UART 记录可分批到达。
 * @param[in] now_us 记录校验时的本地单调微秒。
 * @retval OK 已处理或尚未闭合。
 * @retval EAGAIN 尚未开始或当前不接受命令。
 * @retval EINVAL 记录、目标或长度非法。
 * @retval EBUSY PPS 应答队列满，请求尚未执行。
 * @note Client 的 window_id 固定为零；PPS 应答复用请求 token。
 */
status_t hd21e_client_feed_uart(hd21e_client_t *ctx, uint8_t byte, uint64_t now_us);

/**
 * @brief 标记 UART 字节流出现缺口。
 * @param[in,out] ctx 对象。
 */
void hd21e_client_uart_gap(hd21e_client_t *ctx);

/**
 * @brief 取出一条待送 UART 的上报。
 * @param[in,out] ctx 对象。
 * @param[out] out 记录。
 * @retval OK 已取出。
 * @retval EAGAIN 没有上报。
 * @retval EINVAL 参数为空。
 */
status_t hd21e_client_take_report(hd21e_client_t *ctx, h21e_record_t *out);

#endif
