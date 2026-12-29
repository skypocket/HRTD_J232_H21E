/**
 * @file test_priv_ledger.c
 * @brief 私有协议重放窗口和事务台账主机测试
 * @details 用固定业务帧验证窗口内乱序、重复、过期、回绕、事务去重和结果查询。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 * 2026-12-23 移除 HMAC 标签和认证上下文。
 */
#include "priv_ledger.h"

#include <assert.h>
#include <string.h>

/**
 * @brief 生成一条测试业务消息。
 * @param[in] transaction 事务号。
 * @param[in] counter 计数器。
 * @param[out] bytes 输出消息。
 * @param[out] length 输出长度。
 * @return 编码成功时为 true。
 */
static bool make_message(uint32_t transaction, uint32_t counter,
                         uint8_t *bytes, size_t *length)
{
    uint8_t body[18];

    memset(body, (int)(transaction & 0xFFU), sizeof(body));
    return business_message_encode(0x10U, transaction, counter, body,
                                   (uint16_t)sizeof(body), bytes,
                                   BUSINESS_MESSAGE_MAX, length);
}

/** @brief 验证重放窗口的普通、乱序、重复、过旧和计数回绕。 */
static void test_replay_window(void)
{
    priv_replay_t replay = {0};

    assert(priv_replay_check(&replay, 10U));
    assert(!priv_replay_check(&replay, 10U + UINT32_C(0x80000000)));
    assert(replay.highest == 10U && replay.mask == 1U);
    assert(!priv_replay_check(&replay, 10U));
    assert(priv_replay_check(&replay, 11U));
    assert(priv_replay_check(&replay, 9U));
    assert(!priv_replay_check(&replay, 9U));
    assert(priv_replay_check(&replay, 100U));
    assert(!priv_replay_check(&replay, 60U));
    assert(priv_replay_check(&replay, 70U));

    priv_replay_t wrapped = {0};

    assert(priv_replay_check(&wrapped, 0xFFFFFFFEU));
    assert(priv_replay_check(&wrapped, 0x00000001U));
    assert(priv_replay_check(&wrapped, 0U));
    assert(!priv_replay_check(&wrapped, 0U));
}

/** @brief 验证解析后登记、重放拒绝、事务去重、结果写回和过期回收。 */
static void test_transactions(void)
{
    priv_ledger_t ledger = {0};
    uint8_t message[BUSINESS_MESSAGE_MAX];
    uint8_t duplicate[BUSINESS_MESSAGE_MAX];
    size_t length             = 0U;
    size_t duplicate_length   = 0U;
    business_message_t parsed = {0};

    priv_ledger_init(&ledger);

    /* 无效事务和过期预约都不得占用计数器，修正后的同一帧应可重试。 */
    parsed.transaction = 77U;
    assert(make_message(0U, 1U, message, &length));
    assert(priv_ledger_accept(&ledger, 0U, message, length, 1000U, 5000U, &parsed) == EINVAL);
    assert(!ledger.replay[0].initialized && parsed.transaction == 77U);
    assert(make_message(100U, 1U, message, &length));
    message[1] = 0U;
    assert(priv_ledger_accept(&ledger, 0U, message, length, 1000U, 5000U, &parsed) == EINVAL);
    message[1] = 0x10U;
    assert(priv_ledger_accept(&ledger, 0U, message, length, 1000U, 1000U, &parsed) == EINVAL);
    assert(!ledger.replay[0].initialized && parsed.transaction == 77U);
    assert(priv_ledger_accept(&ledger, 0U, message, length,
                              1000U, 5000U, &parsed) == OK);
    assert(parsed.transaction == 100U && parsed.opcode == 0x10U);
    assert(priv_ledger_complete(&ledger, 0U, 100U, 0U, 0x1234U, 9U));
    priv_txn_t found = {0};

    assert(priv_ledger_find(&ledger, 0U, 100U, &found));
    assert(found.completed && found.result == 0U && found.cursor == 9U);

    assert(make_message(100U, 2U, duplicate, &duplicate_length));
    assert(priv_ledger_accept(&ledger, 0U, duplicate,
                              duplicate_length, 1000U, 5000U, &parsed) == EAGAIN);

    assert(make_message(101U, 2U, message, &length));
    assert(priv_ledger_accept(&ledger, 0U, message, length,
                              1000U, 5000U, &parsed) == OK);
    assert(priv_ledger_complete(&ledger, 0U, 101U, 0U, 0U, 0U));

    assert(make_message(102U, 2U, message, &length));
    assert(priv_ledger_accept(&ledger, 0U, message, length,
                              1000U, 5000U, &parsed) == EAGAIN);

    assert(make_message(103U, 3U, message, &length));
    assert(priv_ledger_accept(&ledger, 0U, message, length,
                              6000U, 7000U, &parsed) == OK);
    priv_ledger_expire(&ledger, 8000U);

    assert(!priv_ledger_find(&ledger, 0U, 100U, &found));

    uint32_t txn = priv_ledger_next_txn(&ledger);

    assert(txn == 1U);
    assert(priv_ledger_begin_tx(&ledger, 1U, 0x11U, txn, 9000U) == OK);
    assert(priv_ledger_begin_tx(&ledger, 1U, 0x11U, txn, 10000U) == OK);
    priv_ledger_expire(&ledger, 10000U);
    assert(!priv_ledger_find(&ledger, 1U, txn, &found));
}

/** @brief 执行台账测试。 @return 全部通过时为零。 */
int main(void)
{
    test_replay_window();
    test_transactions();
    return 0;
}
