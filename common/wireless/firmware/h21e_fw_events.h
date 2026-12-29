/**
 * @file h21e_fw_events.h
 * @brief H21E SDK 到角色任务的有界事件队列
 * @details 回调复制 SDK 借用内存，角色任务串行处理连接及射频事件。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#ifndef H21E_FW_EVENTS_H
#define H21E_FW_EVENTS_H

#include "h21e_wire.h"
#include "sle_common.h"

typedef enum {
    FW_SLE_ENABLED,
    FW_SLE_SCAN_FOUND,
    FW_SLE_SCAN_READY,
    FW_SLE_SCAN_STOPPED,
    FW_SLE_CONNECTION,
    FW_SLE_PAIR,
    FW_SLE_MTU,
    FW_SLE_PROPERTY,
    FW_SLE_DISCOVERED,
    FW_SLE_WRITE_DONE,
    FW_SLE_VALUE,
    FW_SLE_BROADCAST,
    FW_SLE_DESCRIPTOR
} h21e_fw_event_kind_t;

typedef struct {
    h21e_fw_event_kind_t kind; /**< 事件类型，决定下列元数据的含义。 */
    union {
        uint32_t now_us;            /**< 扫描或收包时的本地微秒计数，允许 32 位回绕。 */
        uint32_t disconnect_reason; /**< FW_SLE_CONNECTION 连接状态回调给出的断开原因。 */
        uint32_t client_id;         /**< FW_SLE_MTU 协商结果所属的 SDK 客户端。 */
    };
    uint32_t status;                  /**< 对应 SDK 操作的结果或连接状态。 */
    uint16_t connection;              /**< 本次回调的 SDK 连接句柄。 */
    uint16_t detail;                  /**< 事件附加值，如属性句柄或协商的 MTU。 */
    uint16_t length;                  /**< 随事件复制的有效载荷字节数，允许为零。 */
    sle_addr_t address;               /**< 按值复制的对端地址，发现及连接事件使用。 */
    uint8_t data[H21E_SLE_FRAME_MAX]; /**< 队列持有的正文副本，仅前 length 字节有效。 */
} h21e_fw_event_t;

/**
 * @brief 复制一个 SDK 事件到应用队列。
 * @param[in] event 字段包含 SDK 状态、连接及实际载荷长度。
 * @param[in] data 事件载荷，长度为零时可以为空。
 * @return 成功排队为 true。队满时记录累计丢弃事件数。
 * @note 回调上下文可调用，由 OSAL 临界区保护。
 */
bool h21e_fw_event_post(const h21e_fw_event_t *event, const uint8_t *data);

/**
 * @brief 取出下一条 SDK 事件。
 * @param[out] event 成功时写入完整副本。
 * @return 队列存在事件时为 true。仅角色任务调用。
 */
bool h21e_fw_event_take(h21e_fw_event_t *event);

#if defined(CONFIG_HRTD_J232_ROLE_SERVER)
/**
 * @brief 在事件队列的中断锁保护下检查是否还有待处理的 SDK 事件。
 * @return 队列为空时为 true，供 Server 最后一次休眠门控检查。
 */
bool h21e_fw_event_is_empty(void);
#endif

/**
 * @brief 查询队列从上电起因容量不足丢弃的事件数。
 * @return 当前计数快照。
 */
uint32_t h21e_fw_event_dropped(void);

#endif
