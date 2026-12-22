/**
 * @file test_hd21e_client.c
 * @brief HD-21E Client 角色 API 主机测试
 * @details 用路由发送替身验证单节点队列、广播队列、PPS 命令窗、UART
 *          DATA_TX 入队和 TX_RESULT，不访问 SDK 或硬件串口。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "hd21e_client.h"
#include "h21e_wire.h"
#include "hrtd_j232_timing.h"

#include <assert.h>
#include <string.h>

/** @brief 测试替身统计。 */
static struct {
    uint32_t submits;     /**< 已提交段数。 */
} s_fake;

/**
 * @brief 记录一次连接写入。
 * @param[in] context 未使用。
 * @param[in] frame 编码后的 SLE 值。
 * @param[in] length 值长度。
 * @return 总是 true。
 */
static bool fake_submit(void *context, const uint8_t *frame, size_t length)
{
    (void)context;
    (void)frame;
    (void)length;
    ++s_fake.submits;
    return true;
}

/**
 * @brief 构造一个有效业务消息。
 * @param[in] destination 目的地址。
 * @param[out] body 28 字节正文缓冲。
 * @param[out] msg 消息视图。
 * @return 消息结构。
 */
static hd21e_msg_t make_message(uint8_t destination, uint8_t body[28])
{
    memset(body, 0x5AU, 28U);
    hd21e_msg_t msg = {
        .session = 0x1234U,
        .source = 0U,
        .destination = destination,
        .message_id = 9U,
        .data = body,
        .length = 28U
    };

    return msg;
}

/**
 * @brief 构造 UART DATA_TX 记录并喂入 Client 解析器。
 * @param[in,out] client Client 对象。
 * @param[in] token UART 令牌。
 * @param[in] destination 目的地址。
 * @param[in] now_us 处理时间。
 * @return 最后一条字节的解析结果。
 */
static status_t feed_data_tx(hd21e_client_t *client, uint32_t token, uint8_t destination,
                             uint64_t now_us)
{
    h21e_record_t request = {
        .type = H21E_DATA_TX,
        .token = token,
        .length = (uint16_t)(H21E_TX_HEADER + 28U)
    };
    uint8_t body[28];

    memset(body, 0x33U, sizeof(body));
    request.payload[4] = 0x34U;
    request.payload[5] = 0x12U;
    request.payload[6] = 0U;
    request.payload[7] = destination;
    request.payload[8] = 9U;
    request.payload[9] = 0U;
    request.payload[10] = 28U;
    request.payload[11] = 0U;
    memcpy(request.payload + H21E_TX_HEADER, body, sizeof(body));

    uint8_t frame[H21E_UART_FRAME_MAX];
    size_t length = h21e_encode_uart(&request, frame);

    assert(length > 0U);
    status_t result = OK;

    for (size_t i = 0U; i < length; ++i) {
        result = hd21e_client_feed_uart(client, frame[i], now_us);
    }

    return result;
}

/**
 * @brief 模拟 PWM 接受启动请求，校验已按 UART 小端字段传入脉宽。
 * @param[in] context 可空，测试不持有硬件状态。
 * @param[in] width_us 本次预约的脉宽，单位微秒。
 * @return true，表示已提交模拟硬件。
 */
static bool fake_pps_start(void *context, uint16_t width_us)
{
    (void)context;
    assert(width_us == 10000U);
    return true;
}

/**
 * @brief 为测试模拟停止硬件；没有真实输出引脚。
 * @param[in] context 未使用，可为空。
 */
static void fake_pps_stop(void *context)
{
    (void)context;
}

/**
 * @brief 为布防返回确定的本地时间原点。
 * @param[in] context 未使用，可为空。
 * @return 1000 微秒。
 */
static uint64_t fake_pps_now(void *context)
{
    (void)context;
    return 1000U;
}

/**
 * @brief 验证紧凑计划未经 SSAP 分包便交给非连接广播出口。
 * @param[in] request 非空 24 字节本轮计划，保留上位机的 token。
 * @param[in] until_us 本轮计划子窗结束的微秒。
 * @return true，表示替身接受整条广播。
 */
static bool fake_compact_send(const h21e_record_t *request, uint64_t until_us)
{
    assert(request->type == H21E_COMPACT_TX && request->token == 18U);
    assert(request->length == 24U && request->payload[0] == 0x11U);
    assert(until_us == 1701000U);
    return true;
}

/**
 * @brief 将完整 UART 帧送入角色入口，以覆盖真实的 UART 分发路径。
 * @param[in,out] client 已启动的非空 Client。
 * @param[in] request 非空待编码记录，调用期间借用。
 * @param[in] now_us 接收记录时的单调微秒。
 * @return 最后一个字节完成记录时的分发结果。
 */
static status_t feed_record(hd21e_client_t *client, const h21e_record_t *request, uint64_t now_us)
{
    uint8_t frame[H21E_UART_FRAME_MAX];
    size_t length = h21e_encode_uart(request, frame);
    status_t status = OK;
    assert(length > 0U);
    for (size_t i = 0U; i < length; ++i) {
        status = hd21e_client_feed_uart(client, frame[i], now_us);
    }
    return status;
}

/**
 * @brief 验证紧凑计划在同一共同秒的合法子窗内提交，保留原 UART token。
 * @param[in,out] client PPS 已启动且装配广播替身的非空角色。
 */
static void test_compact_schedule(hd21e_client_t *client)
{
    const h21e_record_t plan = { .type = H21E_COMPACT_TX, .token = 18U, .length = 24U,
                                 .payload = { 0x11U, 0x34U, 0x12U, 42U, 0U, 0U, 0U, 0U } };
    const timing_epoch_t epoch = {
        .second = 42U, .phase_valid = true, .second_valid = true, .pps_mono_us = 1001000U
    };
    h21e_record_t result = { 0 };
    assert(feed_record(client, &plan, 1010000U) == OK);
    (void)hd21e_client_tick(client, &epoch, 1650999U, 4U);
    assert(hd21e_client_take_report(client, &result) == EAGAIN);
    (void)hd21e_client_tick(client, &epoch, 1651000U, 4U);
    assert(hd21e_client_take_report(client, &result) == OK);
    assert(result.type == H21E_TX_RESULT && result.token == 18U && result.payload[0] == OK);
}

/** @brief 验证三个 PPS 命令的线格式、查询 token、状态转换和畸形启动的拒绝。 */
static void test_pps_uart(void)
{
    hd21e_pps_t pps = { 0 };
    const hd21e_pps_ops_t ops = { .start = fake_pps_start, .stop = fake_pps_stop, .now = fake_pps_now };
    const hd21e_client_cfg_t cfg = { .pps = &pps, .compact_send = fake_compact_send };
    hd21e_client_t client;
    h21e_record_t reply = { 0 };
    h21e_record_t start = {
        .type = H21E_PPS_START, .token = 15U, .length = 7U,
        .payload = { 5U, 6U, 42U, 0U, 0U, 0U, 0x10U, 0x27U }
    };
    const h21e_record_t query = { .type = H21E_PPS_STATUS, .token = 16U };
    const h21e_record_t stop = { .type = H21E_PPS_STOP, .token = 17U };

    assert(hd21e_pps_init(&pps, &ops) == OK);
    assert(hd21e_client_init(&client, &cfg) == OK);
    assert(hd21e_client_start(&client) == OK);
    assert(feed_record(&client, &start, 1000U) == EINVAL && pps.state == HD21E_PPS_STOPPED);
    assert(hd21e_client_take_report(&client, &reply) == OK);
    assert(reply.type == 0x97U && reply.token == 15U && reply.payload[1] == EINVAL);
    ++start.length;
    assert(feed_record(&client, &start, 1000U) == OK && pps.state == HD21E_PPS_ARMED);
    assert(hd21e_client_take_report(&client, &reply) == OK);
    assert(reply.payload[0] == H21E_PPS_START && reply.payload[1] == OK);
    assert(hd21e_pps_step(&pps, 1001000U) == OK);
    assert(feed_record(&client, &query, 1001000U) == OK);
    assert(hd21e_client_take_report(&client, &reply) == OK);
    const uint8_t info[] = { HD21E_PPS_RUNNING, 5U, 6U, 42U, 0U, 0U, 0U, 1U, 0U, 0U, 0U };
    assert(reply.type == 0x95U && reply.token == 16U && reply.length == sizeof(info));
    assert(memcmp(reply.payload, info, sizeof(info)) == 0);
    test_compact_schedule(&client);
    assert(feed_record(&client, &stop, 1702000U) == OK && pps.state == HD21E_PPS_STOPPED);
    assert(hd21e_client_take_report(&client, &reply) == OK);
    assert(reply.type == H21E_PPS_RESULT && reply.token == 17U && reply.payload[0] == H21E_PPS_STOP);
}

/** @brief 执行 Client 路由、发送队列和 PPS UART 主机测试。 @return 全部通过时为零。 */
int main(void)
{
    test_pps_uart();
    hd21e_client_t client;
    uint8_t body[28];
    h21e_record_t report;
    const h21e_sender_t sender = { &s_fake, fake_submit, 300U };
    const timing_epoch_t epoch = {
        .time_domain = 2U, .second = 42U, .pps_tick = 0U,
        .pps_mono_us = 1000000U, .tick_hz = 76800000U,
        .phase_valid = true, .second_valid = true, .quality = 1U
    };

    memset(&s_fake, 0, sizeof(s_fake));
    assert(hd21e_client_init(&client, NULL) == OK);
    assert(hd21e_client_start(&client) == OK);
    assert(client_set_peer(&client.route, 1U, 1U, &sender));
    client.route.broadcast = sender;

    hd21e_msg_t msg = make_message(1U, body);

    assert(hd21e_client_submit_one(&client, 1U, &msg, 2000000U) == OK);
    (void)hd21e_client_tick(&client, &epoch, 1750000U, 4U);
    assert(s_fake.submits == 1U);
    assert(hd21e_client_take_report(&client, &report) == OK);
    assert(report.type == H21E_TX_RESULT && report.token == 1U);

    msg = make_message(255U, body);
    assert(hd21e_client_submit_group(&client, 0x01U, &msg, 2000000U) == OK);
    (void)hd21e_client_tick(&client, &epoch, 1660000U, 4U);
    assert(s_fake.submits == 2U);
    assert(hd21e_client_take_report(&client, &report) == OK);
    assert(report.type == H21E_TX_RESULT && report.token == 2U);

    assert(feed_data_tx(&client, 7U, 1U, 1000000U) == OK);
    (void)hd21e_client_tick(&client, &epoch, 1770000U, 4U);
    assert(s_fake.submits == 3U);
    assert(hd21e_client_take_report(&client, &report) == OK);
    assert(report.type == H21E_TX_RESULT && report.token == 7U);

    hd21e_peer_t peer;
    assert(hd21e_client_peer_get(&client, 1U, &peer) == OK);
    assert(peer.online && peer.generation == 1U);

    uint8_t other_body[28];
    hd21e_msg_t other = make_message(2U, other_body);

    assert(hd21e_client_submit_one(&client, 2U, &other, 3000000U) == EAGAIN);
    return 0;
}
