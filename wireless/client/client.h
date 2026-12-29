/**
 * @file client.h
 * @brief H21E Client 三连接透传控制面
 * @details SDK 适配层在绑定、订阅和能力协商完成后注册链路。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#ifndef H21E_CLIENT_H
#define H21E_CLIENT_H

#include "h21e_link.h"

enum {
    CLIENT_NODE_COUNT        = 3,
    CLIENT_GROUP_DESTINATION = 255
};

typedef struct {
    h21e_assembly_t assembly; /**< 此连接独占的重组状态。 */
    h21e_sender_t sender;     /**< 当前连接可用的 SSAP 提交接口。 */
    uint32_t generation;      /**< 重新连接时递增，过滤旧连接回调。 */
    bool online;              /**< 当前代连接可接受提交时为真。 */
} h21e_client_peer_t;

typedef struct {
    h21e_client_peer_t peers[CLIENT_NODE_COUNT]; /**< 按采集节点号减一索引的三条路由。 */
    h21e_sender_t broadcast;                     /**< 由 SDK 适配层填入，未配置时保持全零。 */
    h21e_uart_rx_t uart;                         /**< 常醒 Client 的独立串口解析状态。 */
} h21e_client_t;

/**
 * @brief 将汇集端 UART 字节交给解析器，在有效 DATA_TX 完成时同步路由。
 * @param[in,out] client 事件泵独占的连接及 UART 状态。
 * @param[in] byte DMA 提供的下一字节，零字节也属于帧内容。
 * @param[out] report 产生 TX_RESULT 时写入，调用者应优先排入 UART。
 * @return 是否产生报告。
 */
bool client_receive_uart(h21e_client_t *client, uint8_t byte, h21e_record_t *report);

/**
 * @brief 更新 A/B/C 中一条连接及其代数。
 * @param[in,out] client 初始清零，SDK 事件泵独占。
 * @param[in] node 已和物理地址绑定的业务节点，1 至 3。
 * @param[in] generation SDK 适配层分配的连接代数。
 * @param[in] sender 非空表示链路可用，空代表当前代数断链。
 * @return 事件被应用时为 true，旧代事件被忽略。
 */
bool client_set_peer(h21e_client_t *client, uint8_t node,
                     uint32_t generation, const h21e_sender_t *sender);

/**
 * @brief 按 DATA_TX 目的地址提交至独立连接或广播。
 * @param[in] client 当前路由状态。
 * @param[in] request 已校验 UART 记录，Client 使用窗口 ID 0。
 * @return 本地拒绝、部分交给 SDK 或全部交给 SDK。
 * @note 由常醒 Client 调度器在适当窗口调用，事件泵串行执行。
 */
h21e_send_outcome_t client_submit_data(const h21e_client_t *client, const h21e_record_t *request);

/** @brief SDK 接收事件的 SSAP 值视图和计时。 */
typedef struct {
    const uint8_t *data; /**< 借用的 SDK 接收值，在同步解析完成前有效。 */
    size_t length;       /**< SDK 交付的有效字节数。 */
    uint32_t now_us;     /**< 接收时的单调微秒数，按 32 位回绕。 */
} h21e_client_rx_t;

/**
 * @brief 从指定连接收取分段，验证链路代数和业务封装地址。
 * @param[in,out] client 持有各连接独立的重组槽。
 * @param[in] node 已绑定的业务节点 1 至 3。
 * @param[in] generation 当前事件所属连接代数。
 * @param[in] frame SDK 提供的值和接收时间。
 * @param[out] report 收齐时写入 DATA_RX。
 * @return 是否产生完整 UART 记录。由事件泵串行调用。
 */
bool client_receive_value(h21e_client_t *client, uint8_t node, uint32_t generation,
                          const h21e_client_rx_t *frame, h21e_record_t *report);

#endif
