/**
 * @file priv_ledger.h
 * @brief 私有协议重放窗口与事务台账
 * @details 独立于无线设备，保存每个对端的 32 位认证计数器窗口和有限事务表。
 *          接收路径先检查重放再登记事务，同一命令只允许业务执行一次；发送路径
 *          记录在途事务并接收完成结果。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版，按设计第 5.3 节重放和事务要求建立。
 */
#ifndef PRIV_LEDGER_H
#define PRIV_LEDGER_H

#include "auth.h"
#include "device/status.h"

#include <stdbool.h>
#include <stdint.h>

/** @brief 台账固定容量。 */
enum {
    PRIV_LEDGER_PEER_COUNT = 4,   /**< 对端 0 至 3，0 表示汇集端。 */
    PRIV_LEDGER_TXN_COUNT = 8,    /**< 同时在途或最近完成的事务槽。 */
    PRIV_LEDGER_REPLAY_BITS = 32  /**< 每个对端的计数器窗口宽度。 */
};

/** @brief 单个对端的认证计数器窗口。 */
typedef struct {
    bool initialized;  /**< 是否已经收到过该对端的有效计数器。 */
    uint32_t highest;  /**< 窗口内已接受的最大计数器。 */
    uint32_t mask;     /**< 最高计数器及其前 31 个计数器的已见位。 */
} priv_replay_t;

/** @brief 事务记录。 */
typedef struct {
    bool used;          /**< 槽位是否占用。 */
    bool completed;     /**< 是否已得到业务结果。 */
    uint8_t peer;       /**< 事务所属对端。 */
    uint8_t opcode;     /**< 业务操作码。 */
    uint32_t txn;       /**< 业务事务号。 */
    uint8_t result;     /**< 完成结果，0 为成功。 */
    uint16_t detail;    /**< 业务明细码。 */
    uint32_t cursor;    /**< 持久游标或配置版本。 */
    uint64_t expires_us;/**< 台账记录的最晚保留时刻。 */
} priv_txn_t;

/** @brief 重放窗口和事务表实例，由单一协议任务持有。 */
typedef struct {
    priv_replay_t replay[PRIV_LEDGER_PEER_COUNT]; /**< 各对端独立重放窗口。 */
    priv_txn_t txn[PRIV_LEDGER_TXN_COUNT];        /**< 事务槽。 */
    uint32_t next_txn;                            /**< 本地事务号递增器。 */
} priv_ledger_t;

/**
 * @brief 清零重放窗口和事务表。
 * @param[out] ledger 台账对象。
 * @note 不保留任何旧对端计数器，重放保护从下一个有效消息重新建立。
 */
void priv_ledger_init(priv_ledger_t *ledger);

/**
 * @brief 分配一个非零本地事务号并推进递增器。
 * @param[in,out] ledger 台账对象。
 * @return 非零事务号；回绕时跳过零值。
 */
uint32_t priv_ledger_next_txn(priv_ledger_t *ledger);

/**
 * @brief 登记一个发送中的事务。
 * @param[in,out] ledger 台账对象。
 * @param[in] peer 目标对端 0 至 3。
 * @param[in] opcode 业务操作码。
 * @param[in] txn 事务号。
 * @param[in] expires_us 台账保留期限。
 * @retval OK 已登记或同对端同事务已在途（重试不重复占用槽）。
 * @retval EINVAL 对端、操作码或事务号非法。
 * @retval EBUSY 没有空闲事务槽。
 * @note 调用方在发送失败时仍可复用同一事务号重试，此时保留首次登记。
 */
status_t priv_ledger_begin_tx(priv_ledger_t *ledger, uint8_t peer, uint8_t opcode,
                              uint32_t txn, uint64_t expires_us);

/**
 * @brief 完成一个已登记事务并保存业务结果。
 * @param[in,out] ledger 台账对象。
 * @param[in] peer 对端。
 * @param[in] txn 事务号。
 * @param[in] result 业务结果。
 * @param[in] detail 业务明细码。
 * @param[in] cursor 持久游标或配置版本。
 * @return 找到并更新事务时为 true；未知事务返回 false。
 */
bool priv_ledger_complete(priv_ledger_t *ledger, uint8_t peer, uint32_t txn,
                          uint8_t result, uint16_t detail, uint32_t cursor);

/**
 * @brief 查找指定对端和事务号的记录。
 * @param[in] ledger 台账对象。
 * @param[in] peer 对端 0 至 3。
 * @param[in] txn 事务号。
 * @param[out] out 找到时写入记录副本。
 * @return 找到时为 true；失败时 out 保持不变。
 */
bool priv_ledger_find(const priv_ledger_t *ledger, uint8_t peer, uint32_t txn,
                      priv_txn_t *out);

/**
 * @brief 清理达到保留期限的事务槽。
 * @param[in,out] ledger 台账对象。
 * @param[in] now_us 当前本地时间。
 * @note 用于长时间运行后释放槽位，避免已失效事务永久占用容量。
 */
void priv_ledger_expire(priv_ledger_t *ledger, uint64_t now_us);

/**
 * @brief 检查并登记一个接收计数器。
 * @param[in,out] replay 对端重放窗口。
 * @param[in] counter 认证头中的 32 位计数器。
 * @return 新计数器或窗口内未见计数器为 true；重复或过旧为 false。
 * @note 窗口是 32 位；当新计数器比窗口最大者超前超过 31 时，旧位全部清空。
 */
bool priv_replay_check(priv_replay_t *replay, uint32_t counter);

/**
 * @brief 验证消息认证并在接收事务表中登记，阻止同事务重复执行。
 * @param[in,out] ledger 台账对象。
 * @param[in] context 认证上下文和 HMAC 提供者。
 * @param[in] address 传输层地址和逻辑消息号。
 * @param[in] key 本方向业务密钥。
 * @param[in] bytes 完整业务消息。
 * @param[in] length 消息字节数。
 * @param[in] now_us 当前本地时间。
 * @param[in] deadline_us 事务保留期限。
 * @param[out] message 认证成功且事务首次登记时写入解析结果。
 * @retval OK 已认证并登记事务。
 * @retval EAUTH 标签、格式或地址关联失败。
 * @retval EAGAIN 重放、窗口外旧计数器或重复事务。
 * @retval EBUSY 事务表已满。
 * @retval EINVAL 参数或对端地址非法。
 * @note 返回 OK 后调用方必须执行一次业务，并用 priv_ledger_complete() 写入结果。
 */
status_t priv_ledger_accept(priv_ledger_t *ledger, const auth_context_t *context,
                            const auth_address_t *address, const uint8_t *key,
                            const uint8_t *bytes, size_t length, uint64_t now_us,
                            uint64_t deadline_us, auth_message_t *message);

#endif
