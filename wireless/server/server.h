/**
 * @file server.h
 * @brief H21E Server 窗口和透传控制面
 * @details 平台事件泵串行调用。射频与串口执行层通过状态和记录接口连接。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#ifndef H21E_SERVER_H
#define H21E_SERVER_H

#include "h21e_link.h"
#include "j232_identity.h"

enum {
    SERVER_SCAN = 1U,
    SERVER_RX   = 2U,
    SERVER_TX   = 4U
};

typedef struct {
    j232_identity_t identity;
    h21e_assembly_t assembly;           /**< 连接内业务重组状态。 */
    h21e_assembly_t broadcast_assembly; /**< 广播专用重组槽，与连接内消息隔离。 */
    h21e_uart_rx_t uart;                /**< READY 撤销时使当前解析帧失效。 */
    uint32_t window_id;                 /**< 当前或最近一次受理的窗口编号。 */
    uint32_t opened;                    /**< 窗口起点，32 位单调微秒，含该时刻。 */
    uint32_t closed;                    /**< 窗口终点，32 位单调微秒，不含该时刻。 */
    uint8_t directions;                 /**< 预约的扫描、接收及发送方向位。 */
    uint8_t reported;                   /**< 已经向 MCU 发布的可用方向位。 */
    bool awake;                         /**< 握手允许串口服务时置位。 */
    bool active;                        /**< 已受理且尚未关闭的窗口。 */
    bool opened_reported;               /**< 已发布开窗事件后允许使用对应方向。 */
} h21e_server_t;

typedef struct {
    bool (*install)(j232_identity_t identity);
    h21e_sender_t sender; /**< 已配对、可发送通知的连接。 */
    uint32_t now_us;      /**< 调用前读取的本地单调时间。 */
    uint32_t worst_us;    /**< 整条消息提交及空口完成的已验证上界。 */
    uint8_t node;         /**< 已装配的采集节点地址，1 至 3。 */
} h21e_server_tx_t;

/**
 * @brief 验证窗口 ID、地址和截止余量，再向已配对对端提交完整消息。
 * @param[in] server 事件泵独占的窗口状态。
 * @param[in] tx 平台提供的链路能力、计时和发送上界。
 * @param[in] request 已通过 UART 校验的 DATA_TX。
 * @return 本地拒绝、部分交给 SDK 或全部交给 SDK。
 * @note 发送上界为零时禁止提交。事件泵串行调用。
 */
h21e_send_outcome_t server_submit_data(const h21e_server_t *server, const h21e_server_tx_t *tx,
                                       const h21e_record_t *request);

/**
 * @brief 在事件泵中处理收到的 UART 字节，并应答 WINDOW_SET 或 DATA_TX。
 * @param[in,out] server 采集侧模组窗口与 UART 状态。
 * @param[in] tx 本字节处理时的微秒计时和连接能力，收齐并校验完整帧后使用。
 * @param[in] byte UART 输入流字节。
 * @param[out] report 可立即入 UART 队列的应答。
 * @return 当前字节闭合一条已处理命令时为 true。
 */
bool server_receive_uart(h21e_server_t *server, const h21e_server_tx_t *tx,
                         uint8_t byte, h21e_record_t *report);

/**
 * @brief 更新 WAKE 与串口 READY 的组合状态，撤销窗口时生成结束报告。
 * @param[in,out] server 起始清零，事件泵独占。
 * @param[in] ready WAKE 和 READY 同时有效。
 * @param[out] report 报告存在时写入 WINDOW_STATE。
 * @return 是否产生报告。
 */
bool server_set_ready(h21e_server_t *server, bool ready, h21e_record_t *report);

/**
 * @brief 应答一条 WINDOW_SET，时间基点为 UART 校验通过时刻。
 * @param[in,out] server 事件泵独占的状态。
 * @param[in] request MCU 提交的窗口记录。
 * @param[in] now_us 校验通过时的 32 位单调微秒计数。
 * @param[out] report 复制原令牌的 WINDOW_STATE 应答。
 */
void server_set_window(h21e_server_t *server, const h21e_record_t *request,
                       uint32_t now_us, h21e_record_t *report);

/**
 * @brief 在开启、能力变化和截止边界生成异步窗口报告。
 * @param[in,out] server 事件泵独占的状态。
 * @param[in] now_us 当前单调微秒。
 * @param[in] available 扫描及连接当前可用能力位。
 * @param[out] report 有状态变化时产生的异步报告。
 * @return 是否产生报告。
 */
bool server_poll_window(h21e_server_t *server, uint32_t now_us,
                        uint8_t available, h21e_record_t *report);

/**
 * @brief 查询当前时间下窗口是否允许指定方向。
 * @param[in] server 窗口快照。
 * @param[in] now_us 当前单调微秒。
 * @param[in] directions 需要同时开启的方向。
 * @return 方向全部就绪时为 true，事件泵串行调用。
 */
bool server_window_allows(const h21e_server_t *server, uint32_t now_us, uint8_t directions);

/**
 * @brief 校验紧凑广播封装并原样封装 COMPACT_RX。
 * @param[in] server 当前窗口。
 * @param[in] now_us 空口收齐时刻。
 * @param[in] data 已通过 SLE 完整性检查及发送方绑定检查的应用数据。
 * @param[in] length 实际数据长度。
 * @param[out] report 通过检查时产生的 UART 异步记录。
 * @return 是否产生报告。必须由采集 MCU 校验业务授权。
 */
bool server_receive_compact(const h21e_server_t *server, uint32_t now_us,
                            const uint8_t *data, size_t length, h21e_record_t *report);

/**
 * @brief 在当前窗口内接收 SSAP 数据并尝试完成重组。
 * @param[in,out] server 事件泵独占，断链时清零重组槽。
 * @param[in] now_us 空口收齐本段时刻。
 * @param[in] frame 已验证来源的 SSAP 值。
 * @param[in] length SSAP 实际长度。
 * @param[out] report 完整消息对应的 DATA_RX。
 * @return 是否产生 UART 记录。
 */
bool server_receive_value(h21e_server_t *server, uint32_t now_us,
                          const uint8_t *frame, size_t length, h21e_record_t *report);

/**
 * @brief 接收已绑定汇集端的通用广播分段。
 * @param[in,out] server 与连接接收独立的广播重组状态。
 * @param[in] now_us 空口收齐时的微秒计数。
 * @param[in] frame 已验证发送方地址的广播数据项。
 * @param[in] length 广播数据项长度。
 * @param[out] report 收齐时写入 DATA_RX，业务校验由 MCU 完成。
 * @return 是否产生完整 UART 记录。仅由事件泵调用。
 */
bool server_receive_broadcast(h21e_server_t *server, uint32_t now_us,
                              const uint8_t *frame, size_t length, h21e_record_t *report);

#endif
