/**
 * @file test_hd21e_device.c
 * @brief F407 H21E 设备适配主机测试
 * @details 用假 UART/GPIO 验证异步 BOOT 接收、WINDOW_SET、WINDOW_STATE、
 *          DATA_TX、TX_RESULT 和 DATA_RX 事件转换。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "device/radio.h"
#include "hd21e.h"
#include "j232_endian.h"

#include <assert.h>
#include <string.h>

static struct {
    uint64_t now_us;  /**< 模拟本地时间。 */
    uint64_t reset_start;
    uint64_t reset_end;
    bool ready;       /**< READY 引脚。 */
    bool wake;        /**< WAKE 输出。 */
    uint8_t rx[512];  /**< 待注入的 UART 字节。 */
    size_t rx_length; /**< 待读取字节数。 */
    bool defer_rx;    /**< 模拟首次读取快照后才提交给 DMA 的数据。 */
    uint8_t tx[512];  /**< 最近一次发送的 UART 帧。 */
    size_t tx_length; /**< 最近一次发送长度。 */
} s_io;

/**
 * @brief 记录发送帧。
 * @param[in] ctx 未使用。
 * @param[in] frame 已编码帧。
 * @param[in] length 字节数。
 * @return 总是 true。
 */
static bool fake_send(void *ctx, const uint8_t *frame, size_t length)
{
    (void)ctx;
    if (length > sizeof(s_io.tx)) {
        length = sizeof(s_io.tx);
    }
    memcpy(s_io.tx, frame, length);
    s_io.tx_length = length;
    return true;
}

/**
 * @brief 读出待注入字节。
 * @param[in] ctx 未使用。
 * @param[out] bytes 目标。
 * @param[in] capacity 容量。
 * @param[out] gap 缺口标志。
 * @return 实际读取字节数。
 */
static size_t fake_read(void *ctx, uint8_t *bytes, size_t capacity, bool *gap)
{
    (void)ctx;
    if (s_io.defer_rx) {
        s_io.defer_rx = false;
        *gap = false;
        return 0U;
    }
    size_t count = capacity < s_io.rx_length ? capacity : s_io.rx_length;

    memcpy(bytes, s_io.rx, count);
    memmove(s_io.rx, s_io.rx + count, s_io.rx_length - count);
    s_io.rx_length -= count;
    *gap = false;
    return count;
}

/**
 * @brief 设置 WAKE。
 * @param[in] ctx 未使用。
 * @param[in] asserted 电平。
 */
static void fake_wake(void *ctx, bool asserted)
{
    (void)ctx;
    s_io.wake = asserted;
}

/**
 * @brief 读取 READY。
 * @param[in] ctx 未使用。
 * @return READY 电平。
 */
static bool fake_ready(void *ctx)
{
    (void)ctx;
    return s_io.ready;
}

/**
 * @brief 记录复位边沿，测试在复位前已注入 BOOT，由后续 step 接收。
 * @param[in] ctx 未使用。
 * @param[in] asserted 复位是否为低。
 */
static void fake_reset(void *ctx, bool asserted)
{
    (void)ctx;
    if (asserted) s_io.reset_start = s_io.now_us;
    else s_io.reset_end = s_io.now_us;
}

/**
 * @brief 返回模拟时间。
 * @param[in] ctx 未使用。
 * @return 当前微秒。
 */
static uint64_t fake_now(void *ctx)
{
    (void)ctx;
    return s_io.now_us;
}

/**
 * @brief 推进模拟时间。
 * @param[in] ctx 未使用。
 * @param[in] us 微秒。
 */
static void fake_delay(void *ctx, uint32_t us)
{
    (void)ctx;
    s_io.now_us += us;
}

/**
 * @brief 附加一条 H21E UART 记录到接收队列。
 * @param[in] record 待注入记录。
 */
static void inject(const h21e_record_t *record)
{
    uint8_t frame[H21E_UART_FRAME_MAX];
    size_t length = h21e_encode_uart(record, frame);

    assert(length > 0U);
    assert(s_io.rx_length + length <= sizeof(s_io.rx));
    memcpy(s_io.rx + s_io.rx_length, frame, length);
    s_io.rx_length += length;
}

/**
 * @brief 解码最近一次发送的 UART 帧。
 * @param[out] record 解码结果。
 * @return 成功时为 true。
 */
static bool decode_last_sent(h21e_record_t *record)
{
    h21e_uart_rx_t receiver = {0};

    for (size_t i = 0U; i < s_io.tx_length; ++i) {
        if (h21e_receive_uart(&receiver, s_io.tx[i], record)) {
            return true;
        }
    }

    return false;
}

/**
 * @brief 验证驱动可区分模组启动、建链和断链通知，供状态灯读取。
 * @param[in,out] dev 已启用的假设备。
 * @param[in] data 假设备所绑定的驱动数据，只检查状态。
 */
static void test_link_indication(radio_dev_t *dev, const hd21e_data_t *data)
{
    h21e_record_t report = {.type = H21E_LINK_STATE, .length = 6U};
    assert(!data->link_up);
    report.payload[0] = 1U;
    inject(&report);
    (void)radio_step(dev, s_io.now_us, 4U);
    assert(data->link_up && data->link_up_count == 1U);
    report.payload[0] = 0U;
    inject(&report);
    (void)radio_step(dev, s_io.now_us, 4U);
    assert(!data->link_up);
}

/** @brief 执行 H21E 设备适配主机测试。 @return 全部通过时为零。 */
int main(void)
{
    radio_dev_t dev       = {0};
    hd21e_data_t data     = {0};
    hd21e_config_t config = {
        .identity = {3U, 31U, 222U},
        .scan_lead_us = 15000U,
        .scan_drain_us = 4000U,
        .session = 0x1234U};
    config.io.send     = fake_send;
    config.io.read     = fake_read;
    config.io.wake     = fake_wake;
    config.io.ready    = fake_ready;
    config.io.reset    = fake_reset;
    config.io.now_us   = fake_now;
    config.io.delay_us = fake_delay;

    memset(&s_io, 0, sizeof(s_io));
    s_io.ready  = true;
    s_io.now_us = 100000U;

    h21e_record_t boot = {0};

    h21e_make_boot(&boot);
    inject(&boot);

    assert(hd21e_bind(&dev, &config, &data) == OK);
    assert(radio_init(&dev) == OK);
    assert(s_io.reset_start == 100000U && s_io.reset_end == s_io.reset_start + 13000U);
    assert(s_io.now_us == s_io.reset_end + 2000U);
    assert(!data.boot_seen);
    (void)radio_step(&dev, s_io.now_us, 4U);
    assert(data.boot_seen);
    h21e_record_t ack = {0};
    assert(decode_last_sent(&ack) && ack.type == H21E_INSTALL && ack.payload[1] == 3U);
    ack.type = H21E_INSTALLED;
    ack.payload[1] = 1U;
    inject(&ack);
    (void)radio_step(&dev, s_io.now_us, 4U);
    assert(!data.installed);
    s_io.now_us += 200000U;
    (void)radio_step(&dev, s_io.now_us, 4U);
    assert(decode_last_sent(&ack) && ack.type == H21E_INSTALL && ack.payload[1] == 3U);
    ack.type = H21E_INSTALLED;
    inject(&ack);
    (void)radio_step(&dev, s_io.now_us, 4U);
    assert(data.installed);
    test_link_indication(&dev, &data);

    radio_caps_t caps = {0};

    assert(radio_caps(&dev, &caps) == OK);
    assert(caps.max_payload == H21E_BUSINESS_MAX);

    const uint64_t start        = s_io.now_us + 1000U;
    const uint64_t end          = s_io.now_us + 100000U;
    const radio_window_t window = {
        .start_us   = start,
        .end_us     = end,
        .token      = 5U,
        .generation = 1U,
        .mask       = 7U};

    assert(radio_open_rx(&dev, &window) == OK);
    assert(radio_step(&dev, s_io.now_us, 4U) <= end);
    assert(s_io.wake);

    h21e_record_t window_set = {0};

    assert(decode_last_sent(&window_set));
    assert(window_set.type == H21E_WINDOW_SET && window_set.token == 1U);
    /* 同时包含发送的窗不允许外扩或收缩。 */
    assert(j232_read_le32(window_set.payload + 5U) == 1000U);
    assert(j232_read_le32(window_set.payload + 9U) == 100000U);

    h21e_record_t state = {
        .type   = H21E_WINDOW_STATE,
        .token  = 1U,
        .length = 6U};

    state.payload[0] = 1U;
    state.payload[4] = 0U;
    state.payload[5] = 0U;
    inject(&state);
    s_io.now_us = start;
    assert(radio_step(&dev, s_io.now_us, 4U) <= end);
    assert(data.window_active);

    uint8_t body[28];

    memset(body, 0x5AU, sizeof(body));
    radio_tx_req_t request = {
        .data       = body,
        .len        = sizeof(body),
        .token      = 0x1234U,
        .generation = 1U,
        .meta       = {.session = 0x1234U, .source = 1U, .destination = 0U, .message_id = 5U},
        .due        = {.not_before_us = s_io.now_us, .finish_by_us = s_io.now_us + 10000U}};

    assert(radio_submit_tx(&dev, &request) == OK);
    assert(radio_step(&dev, s_io.now_us, 4U) <= end);
    assert(decode_last_sent(&window_set) && window_set.type == H21E_WINDOW_SET);

    state.token      = 0U;
    state.payload[4] = 4U;
    state.payload[5] = 1U;
    inject(&state);
    assert(radio_step(&dev, s_io.now_us, 4U) <= end);

    h21e_record_t sent = {0};

    assert(decode_last_sent(&sent));
    assert(sent.type == H21E_DATA_TX && sent.token == 0x1234U &&
           sent.payload[0] == 1U && sent.payload[6] == 1U &&
           sent.payload[7] == 0U && sent.payload[8] == 5U &&
           sent.payload[10] == 28U &&
           sent.length == H21E_TX_HEADER + sizeof(body));
    assert(memcmp(sent.payload + H21E_TX_HEADER, body, sizeof(body)) == 0);

    h21e_record_t result = {
        .type   = H21E_TX_RESULT,
        .token  = 0x1234U,
        .length = 2U};

    result.payload[0] = 0U;
    result.payload[1] = 1U;
    inject(&result);
    assert(radio_step(&dev, s_io.now_us, 4U) <= end);

    radio_event_t event = {0};

    assert(radio_take_event(&dev, &event) == OK);
    assert(event.kind == RADIO_EVENT_TX_DONE && event.token == 0x1234U &&
           event.status == OK);

    h21e_record_t rx = {
        .type   = H21E_DATA_RX,
        .token  = 0U,
        .length = 8U + 28U};

    rx.payload[6] = 28U;
    memset(rx.payload + 8U, 0xAAU, 28U);
    inject(&rx);
    assert(radio_step(&dev, s_io.now_us + 1U, 4U) <= end);
    assert(radio_take_event(&dev, &event) == OK);
    assert(event.kind == RADIO_EVENT_RX && event.data_len == rx.length &&
           event.frame_type == H21E_DATA_RX);

    /* 窗口确认丢失时只补发一次，原编号的迟到回执不得激活补发窗口。 */
    radio_window_t retry = window;
    retry.start_us = s_io.now_us;
    retry.end_us   = s_io.now_us + 800000U;
    assert(radio_open_rx(&dev, &retry) == OK);
    (void)radio_step(&dev, s_io.now_us, 4U);
    assert(decode_last_sent(&window_set) && window_set.token == 2U);
    s_io.now_us += 49999U;
    (void)radio_step(&dev, s_io.now_us, 4U);
    assert(data.window_id == 2U);
    (void)radio_step(&dev, ++s_io.now_us, 4U);
    assert(decode_last_sent(&window_set) && window_set.token == 3U);
    state.payload[0] = 2U;
    inject(&state);
    s_io.now_us += 60000U;
    (void)radio_step(&dev, s_io.now_us, 4U);
    assert(!data.window_accepted && data.window_id == 3U);
    state.payload[0] = 3U;
    inject(&state);
    (void)radio_step(&dev, s_io.now_us, 4U);
    assert(data.window_active && data.window_end_us == retry.end_us);

    /* 读块回执已完整到达，前面一帧使回执横跨两批 UART 读取。 */
    while (radio_take_event(&dev, &event) == OK) {}
    request.meta.policy = RADIO_RETRY_READ;
    request.token = 0x2344U;
    request.due.not_before_us = s_io.now_us;
    request.due.finish_by_us = s_io.now_us + 180000U;
    assert(radio_submit_tx(&dev, &request) == OK);
    (void)radio_step(&dev, s_io.now_us, 4U);
    assert(decode_last_sent(&sent) && sent.token == request.token);
    s_io.tx_length = 0;
    h21e_record_t preceding = rx;
    preceding.length = 44U;
    preceding.payload[6] = 36U;
    inject(&preceding);
    result.token = request.token;
    inject(&result);
    assert(s_io.rx_length == 70U);
    s_io.now_us += 32000U;
    (void)radio_step(&dev, s_io.now_us, 4U);
    assert(!s_io.tx_length && !data.tx_pending && !data.diag.send_retries);
    assert(data.diag.rechecks == 1U && data.diag.recheck_hits == 1U);
    assert(radio_take_event(&dev, &event) == OK && event.kind == RADIO_EVENT_RX);
    assert(radio_take_event(&dev, &event) == OK && event.kind == RADIO_EVENT_TX_DONE &&
           event.token == request.token && event.status == OK);

    /* 初读为空，补发前第二次读取才收到回执。 */
    const uint64_t base = s_io.now_us;
    request.token = 0x2346U;
    request.due.not_before_us = base;
    request.due.finish_by_us = base + 180000U;
    assert(radio_submit_tx(&dev, &request) == OK);
    (void)radio_step(&dev, base, 4U);
    assert(s_io.tx_length);
    s_io.tx_length = 0;
    result.token = request.token;
    inject(&result);
    s_io.defer_rx = true;
    s_io.now_us += 32000U;
    (void)radio_step(&dev, s_io.now_us, 4U);
    assert(!s_io.tx_length && !data.tx_pending && data.diag.recheck_hits == 2U);
    assert(radio_take_event(&dev, &event) == OK && event.token == request.token && event.status == OK);

    /* 只读块应答允许有限的模组回执补发。重发必须保持原帧和截止时刻。 */
    while (radio_take_event(&dev, &event) == OK) {}
    request.meta.policy = RADIO_RETRY_READ;
    request.token = 0x2345U;
    request.due.not_before_us = s_io.now_us;
    request.due.finish_by_us = s_io.now_us + 180000U;
    assert(radio_submit_tx(&dev, &request) == OK);
    assert(radio_step(&dev, s_io.now_us, 4U) <= s_io.now_us + 32000U);
    assert(decode_last_sent(&sent) && sent.type == H21E_DATA_TX && sent.token == request.token);
    uint8_t original[512];
    size_t length = s_io.tx_length;
    memcpy(original, s_io.tx, length);
    s_io.tx_length = 0;
    s_io.now_us += 31999U;
    (void)radio_step(&dev, s_io.now_us, 4U);
    assert(!s_io.tx_length);
    (void)radio_step(&dev, ++s_io.now_us, 4U);
    assert(s_io.tx_length == length && !memcmp(original, s_io.tx, length));
    s_io.tx_length = 0;
    s_io.now_us += 48000U;
    (void)radio_step(&dev, s_io.now_us, 4U);
    assert(s_io.tx_length == length && !memcmp(original, s_io.tx, length));
    s_io.tx_length = 0;
    s_io.now_us += 65000U;
    (void)radio_step(&dev, s_io.now_us, 4U);
    assert(!s_io.tx_length);
    result.token = request.token;
    inject(&result);
    (void)radio_step(&dev, s_io.now_us, 4U);
    assert(radio_take_event(&dev, &event) == OK && event.kind == RADIO_EVENT_TX_DONE && event.status == OK);
    assert(radio_take_event(&dev, &event) != OK);

    /* 普通请求不能补发。 */
    request.meta.policy = RADIO_RETRY_NONE;
    ++request.token;
    request.due.not_before_us = s_io.now_us;
    request.due.finish_by_us = s_io.now_us + 90000U;
    assert(radio_submit_tx(&dev, &request) == OK);
    (void)radio_step(&dev, s_io.now_us, 4U);
    s_io.tx_length = 0;
    s_io.now_us += 50000U;
    (void)radio_step(&dev, s_io.now_us, 4U);
    assert(!s_io.tx_length);
    s_io.now_us += 40001U;
    (void)radio_step(&dev, s_io.now_us, 4U);
    assert(radio_take_event(&dev, &event) == OK && event.status == ETIME);
    assert(!s_io.tx_length && data.tx_no_result == 1U && data.diag.send_retries == 2U);

    /* 明确失败立即结束。即使允许重发，临近原截止时也不再发起。 */
    for (unsigned stage = 0U; stage <= 1U; ++stage) {
        ++request.token;
        request.due.not_before_us = s_io.now_us;
        request.due.finish_by_us = s_io.now_us + 36000U;
        assert(radio_submit_tx(&dev, &request) == OK);
        (void)radio_step(&dev, s_io.now_us, 4U);
        assert(s_io.tx_length);
        s_io.tx_length = 0;
        s_io.now_us += 32000U;
        (void)radio_step(&dev, s_io.now_us, 4U);
        assert(!s_io.tx_length);
        h21e_record_t failure = result;
        failure.token = request.token;
        failure.payload[0] = 1U;
        failure.payload[1] = (uint8_t)stage;
        inject(&failure);
        (void)radio_step(&dev, s_io.now_us, 4U);
        assert(radio_take_event(&dev, &event) == OK && event.status == EIO);
        assert(!data.tx_pending && !s_io.tx_length);
    }
    assert(data.tx_rejected == 1U && data.tx_partial == 1U);

    /* OFFER 查询只补发一次，必须复用完整帧，迟到的重复回执不完成两次。 */
    request.meta.policy = RADIO_RETRY_OFFER;
    ++request.token;
    request.due.not_before_us = s_io.now_us;
    request.due.finish_by_us = s_io.now_us + 180000U;
    assert(radio_submit_tx(&dev, &request) == OK);
    (void)radio_step(&dev, s_io.now_us, 4U);
    assert(s_io.tx_length == length);
    memcpy(original, s_io.tx, length);
    s_io.tx_length = 0;
    s_io.now_us += 63999U;
    (void)radio_step(&dev, s_io.now_us, 4U);
    assert(!s_io.tx_length);
    (void)radio_step(&dev, ++s_io.now_us, 4U);
    assert(s_io.tx_length == length && !memcmp(original, s_io.tx, length));
    s_io.tx_length = 0;
    s_io.now_us += 65000U;
    (void)radio_step(&dev, s_io.now_us, 4U);
    assert(!s_io.tx_length);
    result.token = request.token;
    inject(&result);
    inject(&result);
    (void)radio_step(&dev, s_io.now_us, 4U);
    assert(data.diag.duplicate_result == 1U && data.diag.retry_token == request.token);
    assert(data.diag.retry_elapsed_us == 64000U && data.diag.receipt_elapsed_us == 129000U);
    assert(radio_take_event(&dev, &event) == OK && event.status == OK);
    assert(radio_take_event(&dev, &event) != OK);

    /* 迟到的旧令牌不能取代新任务的回执，连接变化必须阻止旧任务补发。 */
    request.meta.policy = RADIO_RETRY_READ;
    ++request.token;
    request.due.not_before_us = s_io.now_us;
    request.due.finish_by_us = s_io.now_us + 80000U;
    assert(radio_submit_tx(&dev, &request) == OK);
    (void)radio_step(&dev, s_io.now_us, 4U);
    assert(s_io.tx_length);
    s_io.tx_length = 0;
    inject(&result);
    const h21e_record_t disconnected = {.type = H21E_LINK_STATE, .length = 6U};
    inject(&disconnected);
    s_io.now_us += 35000U;
    (void)radio_step(&dev, s_io.now_us, 4U);
    assert(data.tx_pending && !s_io.tx_length && data.diag.send_retries == 3U);
    s_io.now_us += 45001U;
    (void)radio_step(&dev, s_io.now_us, 4U);
    assert(!data.tx_pending && !s_io.tx_length && data.tx_no_result == 2U);

    assert(data.diag.read_miss == 1U && data.diag.other_miss == 1U && data.diag.stray == 2U);
    assert(data.diag.miss_length == sizeof(body) && data.diag.miss_token == request.token);
    result.token = request.token;
    inject(&result);
    (void)radio_step(&dev, s_io.now_us, 4U);
    assert(data.diag.late_result == 1U && data.diag.stray == 3U);

    /* 首个通知回执缺失时，80 ms 后只补发一次同一帧，期限仍从建窗请求起算。 */
    while (radio_take_event(&dev, &event) == OK) {}
    request.meta.policy = RADIO_RETRY_NOTICE;
    ++request.token;
    request.due.not_before_us = s_io.now_us + 20000U;
    request.due.finish_by_us = s_io.now_us + 180000U;
    assert(radio_submit_tx(&dev, &request) == OK);
    (void)radio_step(&dev, s_io.now_us, 4U);
    assert(!s_io.tx_length);
    s_io.now_us = request.due.not_before_us;
    (void)radio_step(&dev, s_io.now_us, 4U);
    assert(s_io.tx_length == length);
    memcpy(original, s_io.tx, length);
    s_io.tx_length = 0;
    s_io.now_us += 79999U;
    (void)radio_step(&dev, s_io.now_us, 4U);
    assert(!s_io.tx_length);
    (void)radio_step(&dev, ++s_io.now_us, 4U);
    assert(s_io.tx_length == length && !memcmp(original, s_io.tx, length));
    s_io.tx_length = 0;
    s_io.now_us += 65000U;
    (void)radio_step(&dev, s_io.now_us, 4U);
    assert(!s_io.tx_length);
    s_io.now_us = request.due.finish_by_us + 1U;
    (void)radio_step(&dev, s_io.now_us, 4U);
    assert(data.diag.notice_retries == 1U && data.diag.offer_retries == 1U && data.diag.send_retries == 4U);
    assert(data.diag.notices == 1U && data.diag.notice_miss == 1U && !data.diag.query_miss);
    assert(!s_io.tx_length && !data.tx_pending);

    /* 只给扫描接收窗留回传时间。窗口 ID 和本地硬截止不变。 */
    while (radio_take_event(&dev, &event) == OK) {}
    radio_window_t scan = window;
    scan.mask = 3U;
    scan.start_us = s_io.now_us + 40000U;
    scan.end_us = scan.start_us + 50000U;
    assert(radio_open_rx(&dev, &scan) == OK);
    (void)radio_step(&dev, s_io.now_us, 4U);
    assert(decode_last_sent(&window_set) && window_set.type == H21E_WINDOW_SET);
    assert(j232_read_le32(window_set.payload + 5U) == 25000U);
    assert(j232_read_le32(window_set.payload + 9U) == 86000U);
    assert(data.window_end_us == scan.end_us);
    state.payload[4] = 3U;
    j232_write_le32(state.payload, data.window_id);
    inject(&state);
    s_io.now_us = scan.start_us;
    (void)radio_step(&dev, s_io.now_us, 4U);
    while (radio_take_event(&dev, &event) == OK) {}
    h21e_record_t plan = {.type = H21E_COMPACT_RX, .length = 12U};
    j232_write_le32(plan.payload, data.window_id);
    inject(&plan);
    (void)radio_step(&dev, scan.end_us - 1U, 4U);
    assert(radio_take_event(&dev, &event) == OK && event.kind == RADIO_EVENT_RX);
    inject(&plan);
    s_io.now_us = scan.end_us;
    (void)radio_step(&dev, s_io.now_us, 4U);
    assert(data.diag.scan_ok == 1U && data.diag.scan_late == 1U);
    assert(radio_take_event(&dev, &event) == OK && event.kind == RADIO_EVENT_RX_END);
    assert(radio_take_event(&dev, &event) != OK);
    scan.start_us = s_io.now_us;
    scan.end_us = scan.start_us + 3000U;
    assert(radio_open_rx(&dev, &scan) == OK);
    s_io.tx_length = 0U;
    inject(&plan);
    (void)radio_step(&dev, s_io.now_us, 4U);
    assert(data.diag.scan_changed == 1U && !s_io.tx_length);
    const uint32_t errors = data.protocol_errors;
    plan.length = 2U;
    inject(&plan);
    (void)radio_step(&dev, s_io.now_us, 4U);
    assert(data.diag.scan_short == 1U && data.diag.last_type == H21E_COMPACT_RX);
    assert(data.protocol_errors == errors + 1U && data.diag.compact == 3U);
    assert(!s_io.tx_length && radio_take_event(&dev, &event) != OK);

    assert(radio_stop(&dev, s_io.now_us + 1000U) == OK);
    assert(!s_io.wake);
    return 0;
}
