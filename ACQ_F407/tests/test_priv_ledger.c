/**
 * @file test_priv_ledger.c
 * @brief 私有协议重放窗口和事务台账主机测试
 * @details 用确定性 HMAC 替身验证窗口内乱序、重复、过期、回绕、事务去重和结果查询。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "priv_ledger.h"

#include <assert.h>
#include <string.h>

/**
 * @brief 确定性的测试 HMAC，只用于验证协议台账逻辑。
 * @param[in] key 测试密钥。
 * @param[in] bytes 认证输入。
 * @param[in] length 输入长度。
 * @param[out] tag 固定 16 字节标签。
 * @return 总是 true。
 */
static bool fake_hmac(const uint8_t *key, const uint8_t *bytes, size_t length, uint8_t *tag)
{
    uint8_t value = key[0];

    for (size_t i = 0U; i < length; ++i) {
        value = (uint8_t)(value * 33U + bytes[i]);
    }

    for (size_t i = 0U; i < AUTH_TAG_BYTES; ++i) {
        tag[i] = (uint8_t)(value + i);
    }

    return true;
}

/**
 * @brief 生成一条测试业务消息并签名。
 * @param[in] context 认证上下文。
 * @param[in] address 传输地址。
 * @param[in] key 业务密钥。
 * @param[in] transaction 事务号。
 * @param[in] counter 计数器。
 * @param[out] bytes 输出消息。
 * @param[out] length 输出长度。
 * @return 签发成功时为 true。
 */
static bool make_message(const auth_context_t *context, const auth_address_t *address,
                         const uint8_t *key, uint32_t transaction, uint32_t counter,
                         uint8_t *bytes, size_t *length)
{
    uint8_t body[18];

    memset(body, (int)(transaction & 0xFFU), sizeof(body));
    return auth_sign_message(context, address, key, 0x10U, transaction, counter, body,
                             (uint16_t)sizeof(body), bytes, AUTH_MESSAGE_MAX, length);
}

/** @brief 验证重放窗口的普通、乱序、重复、过旧和计数回绕。 */
static void test_replay_window(void)
{
    priv_replay_t replay = { 0 };

    assert(priv_replay_check(&replay, 10U));
    assert(!priv_replay_check(&replay, 10U));
    assert(priv_replay_check(&replay, 11U));
    assert(priv_replay_check(&replay, 9U));
    assert(!priv_replay_check(&replay, 9U));
    assert(priv_replay_check(&replay, 100U));
    assert(!priv_replay_check(&replay, 60U));
    assert(priv_replay_check(&replay, 70U));

    priv_replay_t wrapped = { 0 };

    assert(priv_replay_check(&wrapped, 0xFFFFFFFEU));
    assert(priv_replay_check(&wrapped, 0x00000001U));
    assert(priv_replay_check(&wrapped, 0U));
    assert(!priv_replay_check(&wrapped, 0U));
}

/** @brief 验证认证后登记、重放拒绝、事务去重、结果写回和过期回收。 */
static void test_transactions(void)
{
    priv_ledger_t ledger;
    const auth_context_t context = {
        .network = 0x01020304U, .session = 0x1234U, .time_domain = 2U,
        .round = 42U, .node = 1U, .hmac = fake_hmac
    };
    const auth_address_t address = {
        .source = 0U, .destination = 1U, .message_id = 7U
    };
    uint8_t key[AUTH_KEY_BYTES];
    uint8_t message[AUTH_MESSAGE_MAX];
    uint8_t duplicate[AUTH_MESSAGE_MAX];
    size_t length = 0U;
    size_t duplicate_length = 0U;
    auth_message_t parsed;

    memset(key, 2, sizeof(key));
    priv_ledger_init(&ledger);

    assert(make_message(&context, &address, key, 100U, 1U, message, &length));
    assert(priv_ledger_accept(&ledger, &context, &address, key, message, length,
                              1000U, 5000U, &parsed) == OK);
    assert(parsed.transaction == 100U && parsed.opcode == 0x10U);
    assert(priv_ledger_complete(&ledger, 0U, 100U, 0U, 0x1234U, 9U));
    priv_txn_t found;

    assert(priv_ledger_find(&ledger, 0U, 100U, &found));
    assert(found.completed && found.result == 0U && found.cursor == 9U);

    assert(make_message(&context, &address, key, 100U, 2U, duplicate, &duplicate_length));
    assert(priv_ledger_accept(&ledger, &context, &address, key, duplicate,
                              duplicate_length, 1000U, 5000U, &parsed) == EAGAIN);

    assert(make_message(&context, &address, key, 101U, 2U, message, &length));
    assert(priv_ledger_accept(&ledger, &context, &address, key, message, length,
                              1000U, 5000U, &parsed) == OK);
    assert(priv_ledger_complete(&ledger, 0U, 101U, 0U, 0U, 0U));

    assert(make_message(&context, &address, key, 102U, 2U, message, &length));
    assert(priv_ledger_accept(&ledger, &context, &address, key, message, length,
                              1000U, 5000U, &parsed) == EAGAIN);

    assert(make_message(&context, &address, key, 103U, 3U, message, &length));
    assert(priv_ledger_accept(&ledger, &context, &address, key, message, length,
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
