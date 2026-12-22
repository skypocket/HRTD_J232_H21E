/**
 * @file priv_ledger.c
 * @brief 私有协议重放窗口和事务台账实现
 * @details 每个对端使用 32 位滑动窗口拒绝重复计数器，事务表只保留有限槽位。
 *          接收路径先完成认证，再登记事务，业务执行后写回结果。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "priv_ledger.h"

#include <string.h>

/**
 * @brief 判断事务表是否至少有一个空闲槽。
 * @param[in] ledger 台账对象。
 * @return 存在空闲槽时为 true。
 */
static bool has_free_slot(const priv_ledger_t *ledger)
{
    for (size_t i = 0U; i < PRIV_LEDGER_TXN_COUNT; ++i) {
        if (!ledger->txn[i].used) {
            return true;
        }
    }

    return false;
}

/**
 * @brief 在对端和事务号中查找槽位。
 * @param[in] ledger 台账对象。
 * @param[in] peer 对端。
 * @param[in] txn 事务号。
 * @return 槽位下标；未找到返回 PRIV_LEDGER_TXN_COUNT。
 */
static size_t find_slot(const priv_ledger_t *ledger, uint8_t peer, uint32_t txn)
{
    for (size_t i = 0U; i < PRIV_LEDGER_TXN_COUNT; ++i) {
        if (ledger->txn[i].used && ledger->txn[i].peer == peer &&
            ledger->txn[i].txn == txn) {
            return i;
        }
    }

    return PRIV_LEDGER_TXN_COUNT;
}

/**
 * @brief 分配一个空闲事务槽。
 * @param[in,out] ledger 台账对象。
 * @return 槽位下标；没有空闲槽返回 PRIV_LEDGER_TXN_COUNT。
 * @note 本函数不执行业务校验，只负责找到首个未使用槽。
 */
static size_t take_free_slot(priv_ledger_t *ledger)
{
    for (size_t i = 0U; i < PRIV_LEDGER_TXN_COUNT; ++i) {
        if (!ledger->txn[i].used) {
            return i;
        }
    }

    return PRIV_LEDGER_TXN_COUNT;
}

/**
 * @brief 清零台账对象。
 * @param[out] ledger 台账对象。
 */
void priv_ledger_init(priv_ledger_t *ledger)
{
    if (ledger != NULL) {
        memset(ledger, 0, sizeof(*ledger));
    }
}

/**
 * @brief 分配一个递增的非零事务号。
 * @param[in,out] ledger 台账对象。
 * @return 事务号。
 */
uint32_t priv_ledger_next_txn(priv_ledger_t *ledger)
{
    if (ledger == NULL) {
        return 0U;
    }

    ++ledger->next_txn;
    if (ledger->next_txn == 0U) {
        ++ledger->next_txn;
    }

    return ledger->next_txn;
}

/**
 * @brief 登记发送中的事务，允许同一事务号重复调用。
 * @param[in,out] ledger 台账对象。
 * @param[in] peer 对端 0 至 3。
 * @param[in] opcode 业务操作码。
 * @param[in] txn 非零事务号。
 * @param[in] expires_us 保留期限。
 * @return OK、EINVAL 或 EBUSY。
 */
status_t priv_ledger_begin_tx(priv_ledger_t *ledger, uint8_t peer, uint8_t opcode,
                              uint32_t txn, uint64_t expires_us)
{
    if (ledger == NULL || peer >= PRIV_LEDGER_PEER_COUNT ||
        opcode == 0U || txn == 0U) {
        return EINVAL;
    }

    size_t slot = find_slot(ledger, peer, txn);

    if (slot != PRIV_LEDGER_TXN_COUNT) {
        if (expires_us > ledger->txn[slot].expires_us) {
            ledger->txn[slot].expires_us = expires_us;
        }
        return OK;
    }

    slot = take_free_slot(ledger);
    if (slot == PRIV_LEDGER_TXN_COUNT) {
        return EBUSY;
    }

    ledger->txn[slot] = (priv_txn_t) {
        .used = true,
        .completed = false,
        .peer = peer,
        .opcode = opcode,
        .txn = txn,
        .expires_us = expires_us
    };
    return OK;
}

/**
 * @brief 保存已登记事务的业务结果。
 * @param[in,out] ledger 台账对象。
 * @param[in] peer 对端。
 * @param[in] txn 事务号。
 * @param[in] result 业务结果。
 * @param[in] detail 业务明细。
 * @param[in] cursor 持久游标或配置版本。
 * @return 找到记录时为 true。
 */
bool priv_ledger_complete(priv_ledger_t *ledger, uint8_t peer, uint32_t txn,
                          uint8_t result, uint16_t detail, uint32_t cursor)
{
    if (ledger == NULL) {
        return false;
    }

    size_t slot = find_slot(ledger, peer, txn);

    if (slot == PRIV_LEDGER_TXN_COUNT) {
        return false;
    }

    ledger->txn[slot].completed = true;
    ledger->txn[slot].result = result;
    ledger->txn[slot].detail = detail;
    ledger->txn[slot].cursor = cursor;
    return true;
}

/**
 * @brief 查询事务记录副本。
 * @param[in] ledger 台账对象。
 * @param[in] peer 对端。
 * @param[in] txn 事务号。
 * @param[out] out 找到时写入。
 * @return 找到时为 true。
 */
bool priv_ledger_find(const priv_ledger_t *ledger, uint8_t peer, uint32_t txn,
                      priv_txn_t *out)
{
    if (ledger == NULL || out == NULL) {
        return false;
    }

    size_t slot = find_slot(ledger, peer, txn);

    if (slot == PRIV_LEDGER_TXN_COUNT) {
        return false;
    }

    *out = ledger->txn[slot];
    return true;
}

/**
 * @brief 回收已经到达保留期限的事务槽。
 * @param[in,out] ledger 台账对象。
 * @param[in] now_us 当前时间。
 */
void priv_ledger_expire(priv_ledger_t *ledger, uint64_t now_us)
{
    if (ledger == NULL) {
        return;
    }

    for (size_t i = 0U; i < PRIV_LEDGER_TXN_COUNT; ++i) {
        if (ledger->txn[i].used && now_us >= ledger->txn[i].expires_us) {
            ledger->txn[i].used = false;
        }
    }
}

/**
 * @brief 滑动窗口检查并登记接收计数器。
 * @param[in,out] replay 对端窗口。
 * @param[in] counter 32 位认证计数器。
 * @return 首次接收或窗口内新计数器为 true。
 * @note 使用有符号差值处理 32 位回绕；旧于窗口前 31 个计数的值直接拒绝。
 */
bool priv_replay_check(priv_replay_t *replay, uint32_t counter)
{
    if (replay == NULL) {
        return false;
    }

    if (!replay->initialized) {
        replay->initialized = true;
        replay->highest = counter;
        replay->mask = 1U;
        return true;
    }

    int32_t difference = (int32_t)(counter - replay->highest);

    if (difference == 0) {
        return false;
    }

    if (difference > 0) {
        uint32_t shift = (uint32_t)difference;

        replay->mask = shift >= PRIV_LEDGER_REPLAY_BITS ? 1U : ((replay->mask << shift) | 1U);
        replay->highest = counter;
        return true;
    }

    uint32_t age = (uint32_t)(-difference);

    if (age >= PRIV_LEDGER_REPLAY_BITS) {
        return false;
    }

    uint32_t bit = UINT32_C(1) << age;

    if ((replay->mask & bit) != 0U) {
        return false;
    }

    replay->mask |= bit;
    return true;
}

/**
 * @brief 认证后登记接收事务，重放或重复事务返回 EAGAIN。
 * @param[in,out] ledger 台账对象。
 * @param[in] context 认证上下文。
 * @param[in] address 对端地址和消息编号。
 * @param[in] key 本方向业务密钥。
 * @param[in] bytes 完整业务消息。
 * @param[in] length 消息字节数。
 * @param[in] now_us 当前时间。
 * @param[in] deadline_us 事务保留期限。
 * @param[out] message 首次登记时写入解析结果。
 * @return OK、EAUTH、EAGAIN、EBUSY 或 EINVAL。
 * @note 在消费重放窗口之前先确认有空闲事务槽，避免表满时永久丢失该计数器。
 */
status_t priv_ledger_accept(priv_ledger_t *ledger, const auth_context_t *context,
                            const auth_address_t *address, const uint8_t *key,
                            const uint8_t *bytes, size_t length, uint64_t now_us,
                            uint64_t deadline_us, auth_message_t *message)
{
    (void)now_us;

    if (ledger == NULL || context == NULL || address == NULL ||
        key == NULL || bytes == NULL || message == NULL ||
        address->source >= PRIV_LEDGER_PEER_COUNT) {
        return EINVAL;
    }

    auth_message_t parsed;

    if (!auth_verify_message(context, address, key, bytes, length, &parsed)) {
        return EAUTH;
    }

    if (find_slot(ledger, address->source, parsed.transaction) != PRIV_LEDGER_TXN_COUNT) {
        return EAGAIN;
    }

    if (!has_free_slot(ledger)) {
        return EBUSY;
    }

    if (!priv_replay_check(&ledger->replay[address->source], parsed.counter)) {
        return EAGAIN;
    }

    status_t status = priv_ledger_begin_tx(ledger, address->source, parsed.opcode,
                                           parsed.transaction, deadline_us);

    if (status != OK) {
        return status;
    }

    *message = parsed;
    return OK;
}
