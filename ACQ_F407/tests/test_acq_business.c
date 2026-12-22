/**
 * @file test_acq_business.c
 * @brief 采集业务接收和版本应答主机测试
 * @details 用确定性 HMAC 和捕获发送回调验证 DATA_RX 解析、认证、VERSION_GET 应答、
 *          重复事务拒绝、未知操作码和畸形帧处理。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "acq_business.h"
#include "h21e_wire.h"

#include <assert.h>
#include <string.h>

static uint8_t s_captured[256]; /**< 最近一次应答消息。 */
static size_t s_captured_length;/**< 应答消息长度。 */
static radio_tx_meta_t s_meta;  /**< 最近一次应答元数据。 */
static unsigned s_send_count;   /**< 应答回调次数。 */
static unsigned s_arm_count;    /**< 已通过鉴权且完成解析的 PPS 布防次数。 */

/**
 * @brief 验证业务层按小端解析时间域与首秒号。
 * @param[in] time_domain 请求指定的测试时间域。
 * @param[in] first_second 首条边沿的测试秒号。
 * @return OK，表示替身已完成布防。
 */
static status_t capture_arm(uint16_t time_domain, uint32_t first_second)
{
    assert(time_domain == 0x0605U && first_second == 0x12345678U);
    ++s_arm_count;
    return OK;
}

/** @brief 确定性测试 HMAC。 @param[in] key 密钥。 @param[in] bytes 输入。 @param[in] length 长度。 @param[out] tag 标签。 @return 总是 true。 */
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

/** @brief 捕获发送回调。 @return 总是 OK。 */
static status_t capture_send(void *context, const uint8_t *frame, size_t length,
                             const radio_tx_meta_t *meta, uint64_t now_us)
{
    (void)context;
    (void)now_us;
    assert(length <= sizeof(s_captured));
    memcpy(s_captured, frame, length);
    s_captured_length = length;
    s_meta = *meta;
    ++s_send_count;
    return OK;
}

/** @brief 读取小端 16 位。 */
static uint16_t get_le16(const uint8_t *bytes)
{
    return (uint16_t)((uint16_t)bytes[0] | ((uint16_t)bytes[1] << 8U));
}

/** @brief 读取小端 32 位。 */
static uint32_t get_le32(const uint8_t *bytes)
{
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8U) |
           ((uint32_t)bytes[2] << 16U) | ((uint32_t)bytes[3] << 24U);
}

/**
 * @brief 用测试密钥签名并构造经过 UART 交付的 DATA_RX 视图。
 * @param[out] rx 视图，借用 storage 中的数据。
 * @param[out] storage 至少能容纳 UART 接收头和最大业务消息的缓冲。
 * @param[in] command 操作码、事务号、计数器及借用的正文。
 * @param[in] message_id 本次签名与接收头所用的逻辑消息号。
 */
static void make_rx(io_rx_t *rx, uint8_t *storage, const auth_message_t *command,
                    uint16_t message_id)
{
    const auth_context_t context = {
        .network = 0x01020304U, .session = 0x1234U, .time_domain = 2U,
        .round = 0U, .node = 1U, .hmac = fake_hmac
    };
    const auth_address_t address = {
        .source = 0U, .destination = 1U, .message_id = message_id
    };
    uint8_t key[AUTH_KEY_BYTES];
    uint8_t message[AUTH_MESSAGE_MAX];
    size_t length = 0U;

    memset(key, 1, sizeof(key));
    assert(auth_sign_message(&context, &address, key, (uint8_t)command->opcode,
                             command->transaction, command->counter, command->body,
                             command->length, message, sizeof(message), &length));

    storage[0] = 0x34U;
    storage[1] = 0x12U;
    storage[2] = 0U;
    storage[3] = 1U;
    storage[4] = (uint8_t)message_id;
    storage[5] = (uint8_t)(message_id >> 8U);
    storage[6] = (uint8_t)length;
    storage[7] = (uint8_t)(length >> 8U);
    memcpy(storage + H21E_RX_HEADER, message, length);

    rx->id = 0U;
    rx->data = storage;
    rx->len = (uint16_t)(H21E_RX_HEADER + length);
    rx->frame_type = H21E_DATA_RX;
    rx->timestamp_us = 1000U;
    rx->quality = 0U;
    rx->generation = 1U;
}

/**
 * @brief 验证认证后的布防、普通 ACK、拒绝重放及非法正文不触碰 PPS。
 * @param[in,out] business 执行命令和保存事务的实例。
 * @param[in] auth 测试认证上下文。
 * @param[in] key 非空的 AUTH_KEY_BYTES 字节台架测试密钥。
 */
static void test_pps_arm(acq_business_t *business, const auth_context_t *auth, const uint8_t *key)
{
    const uint8_t body[] = { 5U, 6U, 0x78U, 0x56U, 0x34U, 0x12U };
    auth_message_t command = {
        .opcode = 0x70U, .transaction = 0x102U, .counter = 3U,
        .body = body, .length = sizeof(body)
    };
    uint8_t storage[H21E_RX_HEADER + AUTH_MESSAGE_MAX];
    io_rx_t rx = { 0 };
    make_rx(&rx, storage, &command, 9U);
    assert(acq_business_handle_rx(business, &rx, 6500U) == OK && s_arm_count == 1U);
    const auth_address_t address = {
        .source = 1U, .destination = 0U, .message_id = s_meta.message_id
    };
    auth_message_t reply = { 0 };
    assert(auth_verify_message(auth, &address, key, s_captured, s_captured_length, &reply));
    assert(reply.opcode == 1U && reply.transaction == command.transaction && reply.length == 8U);
    assert(reply.body[0] == 0x70U && reply.body[1] == 0U);
    assert(acq_business_handle_rx(business, &rx, 6600U) == EAGAIN && s_arm_count == 1U);

    ++command.transaction;
    ++command.counter;
    command.length = 5U;
    make_rx(&rx, storage, &command, 10U);
    assert(acq_business_handle_rx(business, &rx, 6700U) == OK && s_arm_count == 1U);
}

/** @brief 执行业务测试。 @return 全部通过时为零。 */
int main(void)
{
    uint8_t key[AUTH_KEY_BYTES];
    const acq_business_cfg_t cfg = {
        .network = 0x01020304U, .time_domain = 2U, .node = 1U,
        .key = key,
        .hmac = fake_hmac, .arm_pps = capture_arm
    };
    acq_business_t business;
    uint8_t storage[H21E_RX_HEADER + AUTH_MESSAGE_MAX];

    memset(key, 1, sizeof(key));
    assert(acq_business_init(&business, &cfg, capture_send, NULL) == OK);

    io_rx_t rx;
    make_rx(&rx, storage, &(auth_message_t){ .opcode = 0x23U, .transaction = 0x100U, .counter = 1U }, 7U);
    assert(acq_business_handle_rx(&business, &rx, 2000U) == OK);
    assert(s_send_count == 1U && s_captured_length > 0U);
    assert(s_meta.session == 0x1234U && s_meta.source == 1U &&
           s_meta.destination == 0U && s_meta.message_id != 0U);

    const auth_context_t context = {
        .network = 0x01020304U, .session = 0x1234U, .time_domain = 2U,
        .round = 0U, .node = 1U, .hmac = fake_hmac
    };
    const auth_address_t response_address = {
        .source = 1U, .destination = 0U, .message_id = s_meta.message_id
    };
    auth_message_t response;

    assert(auth_verify_message(&context, &response_address, key, s_captured,
                               s_captured_length, &response));
    assert(response.opcode == 0x24U && response.transaction == 0x100U &&
           response.length == 28U);
    assert(get_le32(response.body) == 0x00020000U);
    assert(get_le32(response.body + 4U) == 0x00000407U);
    assert(get_le32(response.body + 8U) == 1U);
    assert(memcmp(response.body + 12U, "HRTDJ232", 8U) == 0);
    assert(response.body[20] == 1U && get_le16(response.body + 21U) == 1U);
    assert(get_le32(response.body + 23U) == 0U && response.body[27] == 0U);

    assert(acq_business_handle_rx(&business, &rx, 3000U) == EAGAIN);
    assert(s_send_count == 1U);

    make_rx(&rx, storage, &(auth_message_t){ .opcode = 0x21U, .transaction = 0x101U, .counter = 2U }, 8U);
    assert(acq_business_handle_rx(&business, &rx, 4000U) == OK);
    assert(s_send_count == 1U && business.rx_count == 2U);

    io_rx_t malformed = { .data = storage, .len = H21E_RX_HEADER,
                          .frame_type = H21E_DATA_RX };
    storage[6] = 0U;
    storage[7] = 0U;
    assert(acq_business_handle_rx(&business, &malformed, 5000U) == EINVAL);
    malformed.frame_type = H21E_COMPACT_RX;
    assert(acq_business_handle_rx(&business, &malformed, 6000U) == OK);
    test_pps_arm(&business, &context, key);
    return 0;
}
