/**
 * @file test_raw_wire.c
 * @brief H21E UART 裸帧长度/CRC 分帧测试
 * @details 验证原始记录保持全 0 载荷，
 *          接收端按长度和 CRC32C 恢复记录，并可在前导噪声后重新同步。
 * @version 0.1.0
 * @date 2026-12-17
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 */
#include "h21e_wire.h"

#include <assert.h>
#include <stdint.h>
#include <string.h>

/**
 * @brief 验证全 0 载荷裸帧、错误前导字节重同步和接收字段恢复。
 * @return 全部通过时返回 0。
 * @return 所有断言通过时返回零。
 */
int main(void)
{
    h21e_record_t input                     = {0};
    h21e_record_t output                    = {0};
    h21e_uart_rx_t receiver                 = {0};
    uint8_t frame[H21E_UART_FRAME_MAX]      = {0};
    uint8_t noisy[H21E_UART_FRAME_MAX + 3U] = {0xAA, 0xBB, 0xCC};

    /* 超长输入不得写输出。满长裸帧在最后一个 CRC 字节到达前不能发布。 */
    input.length = H21E_UART_PAYLOAD_MAX + 1U;
    frame[0]     = 0xA5U;
    assert(h21e_encode_uart(&input, frame) == 0U && frame[0] == 0xA5U);
    input.length = H21E_UART_PAYLOAD_MAX;
    input.type   = H21E_DATA_TX;
    assert(h21e_encode_uart(&input, frame) == H21E_UART_RAW_MAX);
    for (size_t i = 0U; i < H21E_UART_RAW_MAX; ++i) {
        assert(h21e_receive_uart(&receiver, frame[i], &output) == (i + 1U == H21E_UART_RAW_MAX));
    }
    assert(output.length == H21E_UART_PAYLOAD_MAX && receiver.length == 0U);
    h21e_uart_gap(&receiver);
    input.token  = 0x12345678U;
    input.length = 16U;
    memset(input.payload, 0, input.length);

    size_t length   = h21e_encode_uart(&input, frame);
    size_t expected = (size_t)H21E_UART_HEADER + input.length + H21E_CRC_SIZE;

    assert(length == expected);
    assert(memcmp(frame + H21E_UART_HEADER, input.payload, input.length) == 0);

    memcpy(noisy + 3U, frame, length);
    for (size_t i = 0U; i < length + 3U; ++i) {
        if (h21e_receive_uart(&receiver, noisy[i], &output)) {
            break;
        }
    }

    assert(output.type == input.type);
    assert(output.token == input.token);
    assert(output.length == input.length);
    assert(memcmp(output.payload, input.payload, input.length) == 0);

    h21e_radio_info_t info = {
        .flags             = H21E_RADIO_AWAKE | H21E_RADIO_ADVERTISING,
        .fail_stage        = 4U,
        .attempts          = 7U,
        .ok                = 5U,
        .fail              = 2U,
        .last_status       = 0x12345678U,
        .write_calls       = 3U,
        .write_accepts     = 1U,
        .write_last_status = 7U,
        .pair_status       = 0U,
        .auth_status       = 0x11223344U,
        .property_handle   = 17U,
        .descriptor_handle = 18U,
        .write_handle      = 17U,
        .write_length      = 2U,
        .write_type        = 2U,
        .access            = 1U,
        .subscribed        = 0U,
        .auth_algo         = 3U,
        .auth_bond         = 1U,
        .auth_integrity    = 1U,
        .pair_events       = 2U,
        .auth_events       = 1U,
        .sec_status        = 0U,
        .clear_status      = 0U,
        .build_id          = "v0.3.0 test build"};
    h21e_radio_info_t parsed = {0};
    h21e_record_t radio      = {0};

    h21e_make_radio_info(&radio, &info);
    assert(radio.type == H21E_RADIO_INFO);
    assert(radio.token == 0U);
    assert(radio.length == H21E_RADIO_INFO_LEN);
    assert(h21e_parse_radio_info(&radio, &parsed));
    assert(parsed.flags == info.flags);
    assert(parsed.fail_stage == info.fail_stage);
    assert(parsed.attempts == info.attempts);
    assert(parsed.ok == info.ok);
    assert(parsed.fail == info.fail);
    assert(parsed.last_status == info.last_status);
    assert(parsed.write_calls == info.write_calls);
    assert(parsed.write_accepts == info.write_accepts);
    assert(parsed.write_last_status == info.write_last_status);
    assert(parsed.pair_status == info.pair_status);
    assert(parsed.auth_status == info.auth_status);
    assert(parsed.property_handle == info.property_handle);
    assert(parsed.descriptor_handle == info.descriptor_handle);
    assert(parsed.write_handle == info.write_handle);
    assert(parsed.write_length == info.write_length);
    assert(parsed.write_type == info.write_type);
    assert(parsed.access == info.access);
    assert(parsed.subscribed == info.subscribed);
    assert(parsed.auth_algo == info.auth_algo);
    assert(parsed.auth_bond == info.auth_bond);
    assert(parsed.auth_integrity == info.auth_integrity);
    assert(parsed.pair_events == info.pair_events);
    assert(parsed.auth_events == info.auth_events);
    assert(parsed.sec_status == info.sec_status);
    assert(parsed.clear_status == info.clear_status);
    assert(strcmp(parsed.build_id, info.build_id) == 0);

    radio.length = H21E_RADIO_INFO_LEN - 1U;
    assert(!h21e_parse_radio_info(&radio, &parsed));
    return 0;
}
