/** @file transfer.h @brief 汇集侧授权的故障读取和维护会话。 */
#ifndef ACQ_TRANSFER_H
#define ACQ_TRANSFER_H
#include "bench_record.h"
#include "device/radio_timing.h"
#include "business_frame.h"
#include "j232_transfer.h"
#include <stdint.h>
#include <stdbool.h>
typedef struct {
    uint32_t id;      /**< 非零的上传或升级任务号。 */
    uint32_t record;  /**< 本次上传的故障计数。 */
    uint16_t session; /**< 汇集节点指定的连接会话。 */
    uint64_t expiry;  /**< 无活动截止时刻，单位微秒。 */
    bool maintenance; /**< 互斥使用升级通道。 */
    uint8_t served[19]; /**< 152 块逐块去重，只有全部提供后才能确认。 */
    uint32_t closed_id; /**< 完整确认的应答重发缓存。 */
    uint16_t closed_session;
    uint64_t closed_tick; /**< 同会话恢复授权时防止沿用不同录波的分块位图。 */
    bool aux;         /**< 本次记录包含完整四路快照。 */
} transfer_t;
typedef struct {
    const bench_record_t *wave; /**< 当前主录波，主循环只读。 */
    const uint16_t *aux;        /**< 同次故障的 ADC2 快照或空。 */
    uint32_t rate;              /**< 主通道每秒样本数。 */
    void (*monitor)(uint8_t *out); /**< 主线程按需生成 128 字节诊断，未实现时为空。 */
    uint16_t slow_phase; /**< 延迟 tick 加一，零表示未抽取。 */
    bool pending; /**< 仍在等待后窗，拒绝提前下发不完整记录。 */
} transfer_source_t;
/** @brief 生成发送策略和绝对期限。主动通知不重发，查询和写命令分开处理。 */
radio_tx_policy_t transfer_tx_plan(uint8_t opcode, bool queried, bool success, bool spaced,
                                   uint64_t now, io_due_t *due);

/** @brief 单节点主循环处理已校验的业务命令，先检查授权再读取样本。
 * @param[in,out] state 由调用方零初始化。 @param[in] src 本轮快照，借用至返回。
 * @param[in] session 非零连接会话。 @param[in] now 单调微秒。 @param[in] msg 已解析请求。
 * @param[out] out 至少 160 字节。 @return 包含首字节状态的回复长度。 */
uint16_t transfer_handle(transfer_t *state, const transfer_source_t *src, uint16_t session, uint64_t now, const business_message_t *msg, uint8_t *out);
#endif
