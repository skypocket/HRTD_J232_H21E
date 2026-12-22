/**
 * @file h21e_link.h
 * @brief H21E 单连接分段收发接口
 * @details 每条连接分别持有一个重组实例。Client 和 Server 均由串行事件泵调用。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#ifndef H21E_LINK_H
#define H21E_LINK_H

#include "h21e_wire.h"

typedef struct {
    uint8_t data[H21E_BUSINESS_MAX];
    uint8_t received[H21E_BUSINESS_MAX / 8];
    uint32_t expires;
    uint16_t count;
    uint16_t total;
    uint16_t session;
    uint16_t message_id;
    uint8_t source;
    uint8_t destination;
    bool complete;
} h21e_assembly_t;

/** @brief 提交一段 SSAP 值。调用返回前须复制数据，失败时允许后续重传。 */
typedef bool (*h21e_submit_t)(void *context, const uint8_t *frame, size_t length);

typedef struct {
    void *context;             /**< 平台连接句柄或路由上下文。 */
    h21e_submit_t submit;      /**< 非空提交函数。 */
    size_t max_value;          /**< SDK 当前允许的 SSAP 值长。 */
} h21e_sender_t;

/**
 * @brief 把 DATA_TX 按当前链路有效值长度切分，逐段交给适配层。
 * @param[in] sender 连接提交接口，数据必须在回调返回前完成拷贝。
 * @param[in] record 已走角色、令牌及窗口检查的 UART DATA_TX。
 * @return 无分段提交、部分提交或已提交整条逻辑消息。
 * @note 在事件泵线程调用；返回值不代表链路或业务确认。
 */
h21e_send_outcome_t h21e_submit_record(const h21e_sender_t *sender, const h21e_record_t *record);

/**
 * @brief 接收任何顺序到达的 SLE 分段，收齐后输出 DATA_RX。
 * @param[in,out] assembly 初始清零，断链、重新绑定或代数变化时重新清零。
 * @param[in] segment 已经过 h21e_decode_segment 校验。
 * @param[in] now_us 32 位单调微秒计数，允许计数器回绕。
 * @param[out] record 完整时写入。
 * @retval true 输出可立即交付 UART。
 * @retval false 未收齐、重复、身份不同或内容冲突。
 * @note 同一连接一次重组一条消息；事件泵必须串行调用。
 */
bool h21e_reassemble(h21e_assembly_t *assembly, const h21e_segment_t *segment,
                     uint32_t now_us, h21e_record_t *record);

#endif
