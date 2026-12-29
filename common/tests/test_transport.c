/**
 * @file test_transport.c
 * @brief H21E 传输层回归测试
 * @details 覆盖 UART 恢复、SLE 分段、三连接路由和窗口回绕。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "client.h"
#include "server.h"

#include <assert.h>
#include <string.h>

enum {
    TEST_UART_TOKEN = 0x12340001U,
    TEST_MTU_VALUE  = 85U,
    TEST_TARGET     = 2U
};

/**
 * @brief 驱动解析器接收一条候选帧。
 * @param[in,out] receiver UART 流状态。
 * @param[in] frame 输入字节，H21E UART 裸帧。
 * @param[in] length 字节长度。
 * @param[out] record 成功解码的记录。
 * @return 流中是否通过一条有效记录。
 */
static bool feed(h21e_uart_rx_t *receiver, const uint8_t *frame, size_t length, h21e_record_t *record)
{
    bool accepted = false;

    for (size_t i = 0U; i < length; ++i) {
        accepted |= h21e_receive_uart(receiver, frame[i], record);
    }

    return accepted;
}

/** @brief 校验 CRC 标准向量、最长数据、字节破坏和 DMA 缺口后恢复。 */
static void test_uart(void)
{
    static const uint8_t check[] = "123456789";
    h21e_uart_rx_t receiver      = {0};
    h21e_record_t source         = {.type = H21E_DATA_TX, .token = TEST_UART_TOKEN, .length = H21E_UART_PAYLOAD_MAX};
    h21e_record_t result         = {0};
    uint8_t frame[H21E_UART_FRAME_MAX];

    assert(h21e_crc32c(check, sizeof(check) - 1U) == 0xE3069283U);
    memset(source.payload, 0xAB, sizeof(source.payload));
    size_t length = h21e_encode_uart(&source, frame);

    assert(length <= sizeof(frame));
    assert(feed(&receiver, frame, length, &result));
    assert(result.type == source.type && result.token == source.token && result.length == source.length);
    assert(memcmp(source.payload, result.payload, source.length) == 0);
    frame[30] ^= 1U;
    assert(!feed(&receiver, frame, length, &result));
    frame[30] ^= 1U;
    h21e_uart_gap(&receiver);
    assert(feed(&receiver, frame, length, &result));

    for (size_t i = 0U; i < sizeof(frame) + 10U; ++i) {
        assert(!h21e_receive_uart(&receiver, 1U, &result));
    }

    assert(!h21e_receive_uart(&receiver, 0U, &result));
    assert(feed(&receiver, frame, length, &result));
}

typedef struct {
    unsigned int segments;      /**< 模拟链路已接收的分段数。 */
    unsigned int segment_limit; /**< 达到此上限后模拟拒绝提交。 */
    h21e_assembly_t assembly;   /**< 模拟对端重组槽。 */
    h21e_record_t received;     /**< 收齐后用于断言的 UART 记录。 */
} test_link_t;

/**
 * @brief 记录客户端实际提交的分段，并在伪连接内重组。
 * @param[in,out] context 伪连接上下文。
 * @param[in] frame 实际传给适配层的 SSAP 值。
 * @param[in] length SSAP 值长。
 * @return 模拟 SDK 接受。
 */
static bool loop_connection(void *context, const uint8_t *frame, size_t length)
{
    test_link_t *link      = context;
    h21e_segment_t segment = {0};

    if (link->segment_limit != 0U && link->segments == link->segment_limit) {
        return false;
    }

    assert(length <= TEST_MTU_VALUE);
    assert(h21e_decode_segment(frame, length, &segment));
    ++link->segments;
    bool complete = h21e_reassemble(&link->assembly, &segment, link->segments, &link->received);

    assert(complete == (segment.offset + segment.length == segment.total));
    return true;
}

/** @brief 从真实 UART 裸帧字节流提交采集侧上行，检验窗口截止和部分发送结果。 */
static void test_server_submit(void)
{
    h21e_server_t server      = {0};
    test_link_t link          = {.segment_limit = 1U};
    const h21e_server_tx_t tx = {.sender   = {&link, loop_connection, TEST_MTU_VALUE},
                                 .now_us   = 100U,
                                 .worst_us = 8U,
                                 .node     = 1U};
    h21e_record_t request     = {.type = H21E_WINDOW_SET, .token = TEST_UART_TOKEN, .length = 13U, .payload = {1, 0, 0, 0, SERVER_TX, 0, 0, 0, 0, 30, 0, 0, 0}};
    h21e_record_t report      = {0};
    uint8_t wire[H21E_UART_FRAME_MAX];

    assert(!server_set_ready(&server, true, &report));
    server_set_window(&server, &request, tx.now_us, &report);
    assert(report.payload[5] == 0U);
    assert(server_poll_window(&server, tx.now_us, SERVER_TX, &report));
    memset(request.payload, 0, sizeof(request.payload));
    request.type        = H21E_DATA_TX;
    request.length      = H21E_UART_PAYLOAD_MAX;
    request.payload[0]  = 1U;
    request.payload[6]  = 1U;
    request.payload[11] = 1U;
    size_t length       = h21e_encode_uart(&request, wire);

    for (size_t i = 0U; i < length; ++i) {
        assert(server_receive_uart(&server, &tx, wire[i], &report) == (i + 1U == length));
    }

    assert(report.type == H21E_TX_RESULT && report.token == TEST_UART_TOKEN);
    assert(report.payload[0] == 1U && report.payload[1] == H21E_TX_SUBMITTED);
    h21e_server_tx_t late = tx;

    late.now_us += 22U;
    assert(server_submit_data(&server, &late, &request) == H21E_SEND_REJECTED);
    assert(link.segments == 1U);
}

/**
 * @brief 验证 Server 接受新协议最短的 12 字节业务消息，不沿用旧 28 字节下限。
 * @note 旧版长度检查会在这里把状态上报或空正文请求判为本地拒绝。
 */
static void test_server_min_business(void)
{
    h21e_server_t server      = {0};
    test_link_t link          = {0};
    const h21e_server_tx_t tx = {.sender   = {&link, loop_connection, TEST_MTU_VALUE},
                                 .now_us   = 100U,
                                 .worst_us = 8U,
                                 .node     = 1U};
    h21e_record_t window      = {.type = H21E_WINDOW_SET, .token = TEST_UART_TOKEN, .length = 13U, .payload = {1, 0, 0, 0, SERVER_TX, 0, 0, 0, 0, 30, 0, 0, 0}};
    h21e_record_t request     = {.type = H21E_DATA_TX, .token = TEST_UART_TOKEN, .length = H21E_TX_HEADER + H21E_BUSINESS_MIN};
    h21e_record_t report      = {0};
    uint8_t wire[H21E_UART_FRAME_MAX];

    assert(!server_set_ready(&server, true, &report));
    server_set_window(&server, &window, tx.now_us, &report);
    assert(report.payload[5] == 0U);
    assert(server_poll_window(&server, tx.now_us, SERVER_TX, &report));

    request.payload[0]  = 1U;
    request.payload[4]  = 0x34U;
    request.payload[5]  = 0x12U;
    request.payload[6]  = 1U;
    request.payload[7]  = 0U;
    request.payload[8]  = 2U;
    request.payload[10] = (uint8_t)H21E_BUSINESS_MIN;
    memset(request.payload + H21E_TX_HEADER, 0x5AU, H21E_BUSINESS_MIN);
    size_t length = h21e_encode_uart(&request, wire);

    for (size_t i = 0U; i < length; ++i) {
        assert(server_receive_uart(&server, &tx, wire[i], &report) == (i + 1U == length));
    }

    assert(report.type == H21E_TX_RESULT && report.token == TEST_UART_TOKEN);
    assert(report.payload[0] == 0U && report.payload[1] == H21E_TX_SUBMITTED);
    assert(link.segments == 1U);
    assert(link.received.length == H21E_RX_HEADER + H21E_BUSINESS_MIN);
    assert(memcmp(link.received.payload + H21E_RX_HEADER,
                  request.payload + H21E_TX_HEADER, H21E_BUSINESS_MIN) == 0);
}

/** @brief 验证目的连接独立、最长消息分段及重连后失效的旧代断链事件。 */
static void test_client_route(void)
{
    h21e_client_t client  = {0};
    test_link_t unused    = {0};
    test_link_t target    = {0};
    h21e_sender_t first   = {&unused, loop_connection, TEST_MTU_VALUE};
    h21e_sender_t second  = {&target, loop_connection, TEST_MTU_VALUE};
    h21e_record_t request = {.type = H21E_DATA_TX, .token = TEST_UART_TOKEN, .length = H21E_UART_PAYLOAD_MAX};

    request.payload[7]  = TEST_TARGET;
    request.payload[11] = 1U;
    for (unsigned int i = 0U; i < H21E_BUSINESS_MAX; ++i) {
        request.payload[H21E_TX_HEADER + i] = (uint8_t)i;
    }

    assert(h21e_generation_next(UINT32_MAX) == 1U);
    assert(client_set_peer(&client, 1U, UINT32_MAX, &first));
    assert(client_set_peer(&client, 1U, 1U, &first));
    assert(!client_set_peer(&client, 1U, UINT32_MAX, &first));
    assert(!client_set_peer(&client, 1U, UINT32_C(0x80000001), &first));
    assert(client_set_peer(&client, TEST_TARGET, 1U, &second));
    assert(client_set_peer(&client, TEST_TARGET, 2U, &second));
    assert(!client_set_peer(&client, TEST_TARGET, 1U, NULL));
    assert(client_submit_data(&client, &request) == H21E_SEND_ACCEPTED);
    assert(unused.segments == 0U && target.segments == 4U);
    assert(target.received.length == H21E_RX_HEADER + H21E_BUSINESS_MAX);
    assert(memcmp(target.received.payload + H21E_RX_HEADER,
                  request.payload + H21E_TX_HEADER, H21E_BUSINESS_MAX) == 0);
    assert(client_set_peer(&client, TEST_TARGET, 2U, NULL));
    assert(client_submit_data(&client, &request) == H21E_SEND_REJECTED);
}

/** @brief 用设计快传向量校验扫描独立、原字节转发和 32 位微秒回绕。 */
static void test_window(void)
{
    static const uint8_t plan[] = {
        0x11, 0x34, 0x12, 0x2a, 0, 0, 0, 0x11, 5, 0, 0, 0};
    h21e_server_t server  = {0};
    h21e_record_t request = {
        .type = H21E_WINDOW_SET, .token = TEST_UART_TOKEN, .length = 13U, .payload = {1, 0, 0, 0, SERVER_SCAN | SERVER_RX, 10, 0, 0, 0, 30, 0, 0, 0}};
    h21e_record_t report = {0};
    uint32_t start       = UINT32_MAX - 20U;

    assert(!server_set_ready(&server, true, &report));
    server_set_window(&server, &request, start, &report);
    assert(report.token == TEST_UART_TOKEN && report.payload[5] == 0U);
    assert(!server_poll_window(&server, start + 9U, SERVER_SCAN, &report));
    assert(server_poll_window(&server, start + 10U, SERVER_SCAN, &report));
    assert(report.token == 0U && report.payload[4] == SERVER_SCAN && report.payload[5] == 1U);
    assert(!server_window_allows(&server, start + 11U, SERVER_RX));
    assert(server_receive_compact(&server, start + 29U, plan, sizeof(plan), &report));
    assert(report.type == H21E_COMPACT_RX && report.length == sizeof(plan) + 4U);
    assert(memcmp(report.payload + 4U, plan, sizeof(plan)) == 0);
    assert(!server_receive_compact(&server, start + 30U, plan, sizeof(plan), &report));
    assert(server_poll_window(&server, start + 30U, SERVER_SCAN, &report));
    assert(report.payload[5] == 2U);
    server_set_window(&server, &request, start + 30U, &report);
    assert(report.payload[5] == 3U);
}

/** @brief 边界错误不得重置正在重组的分段，也不得改写调用者的输出。 */
static void test_segment_limits(void)
{
    const uint8_t data[H21E_BUSINESS_MIN] = {1U};
    h21e_segment_t segment                = {.total = sizeof(data), .length = 1U, .data = data};
    h21e_assembly_t assembly              = {0};
    h21e_record_t record                  = {.token = TEST_UART_TOKEN};
    uint8_t frame[H21E_SLE_FRAME_MAX]     = {0};

    frame[0] = 0x5AU;
    assert(h21e_encode_segment(NULL, frame, sizeof(frame)) == 0U);
    assert(h21e_encode_segment(&segment, NULL, sizeof(frame)) == 0U);
    assert(h21e_encode_segment(&segment, frame, H21E_SLE_HEADER + H21E_CRC_SIZE) == 0U);
    assert(frame[0] == 0x5AU);
    assert(!h21e_reassemble(&assembly, &segment, 1U, &record));
    assert(assembly.count == 1U);
    segment.offset = sizeof(data);
    assert(!h21e_reassemble(&assembly, &segment, 2U, &record));
    assert(assembly.count == 1U && record.token == TEST_UART_TOKEN);
    segment.offset = 1U;
    segment.length = sizeof(data) - 1U;
    segment.data   = NULL;
    assert(!h21e_reassemble(&assembly, &segment, 3U, &record));
    assert(h21e_encode_segment(&segment, frame, sizeof(frame)) == 0U);
    segment.data = data + 1U;
    assert(h21e_reassemble(&assembly, &segment, 4U, &record));
    assert(memcmp(record.payload + H21E_RX_HEADER, data, sizeof(data)) == 0);
}

/**
 * @brief 运行协议与角色状态回归用例，断言失败时返回异常进程状态。
 * @return 全部通过时返回 0。
 */
int main(void)
{
    test_segment_limits();
    test_uart();
    test_client_route();
    test_window();
    test_server_submit();
    test_server_min_business();
    return 0;
}
