/**
 * @file test_hd21e_server.c
 * @brief HD-21E Server 角色 API 主机测试
 * @details 用平台替身验证唤醒握手、WINDOW_SET/WINDOW_STATE、发送队列、
 *          TX_RESULT、窗口关闭和休眠条件，不依赖 SDK 或真实串口。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "hd21e_server.h"
#include "h21e_wire.h"
#include "hrtd_j232_status.h"

#include <assert.h>
#include <string.h>

/** @brief 测试替身的平台状态。 */
typedef struct {
    hd21e_server_t *server; /**< 被测对象，供回调观察。 */
    bool wake;              /**< 当前 WAKE 电平。 */
    bool ready;             /**< READY 输出。 */
    uint8_t available;      /**< 平台能力位。 */
    uint32_t submits;       /**< 已提交的发送段数。 */
    uint32_t last_length;   /**< 最近一次提交的字节数。 */
} fake_t;

static fake_t s_fake; /**< 回调共享的测试上下文。 */

/**
 * @brief 记录一次分段提交并返回成功。
 * @param[in] context 未使用。
 * @param[in] frame 已编码 SLE 值。
 * @param[in] length 值长度。
 * @return 总是 true，用于验证上层终态转换。
 * @note 不在测试中校验帧内容，帧内容由 h21e_link 专用测试覆盖。
 */
static bool fake_submit(void *context, const uint8_t *frame, size_t length)
{
    (void)context;
    (void)frame;
    ++s_fake.submits;
    s_fake.last_length = (uint32_t)length;
    return true;
}

/**
 * @brief 返回平台当前连接能力。
 * @param[in] context fake_t。
 * @param[in] now_us 当前时间。
 * @return h21e_server_tx_t，sender 在在线时有效。
 */
static h21e_server_tx_t fake_link(void *context, uint32_t now_us)
{
    fake_t *fake        = context;
    h21e_server_tx_t tx = {
        .now_us   = now_us,
        .worst_us = 1000U,
        .node     = 1U};

    if (fake->ready) {
        tx.sender = (h21e_sender_t){fake, fake_submit, 300U};
    }

    return tx;
}

/**
 * @brief 返回平台能力位。
 * @param[in] context fake_t。
 * @return 能力位图。
 */
static uint8_t fake_available(void *context)
{
    return ((fake_t *)context)->available;
}

/**
 * @brief 返回 WAKE 电平。
 * @param[in] context fake_t。
 * @return WAKE 为高时 true。
 */
static bool fake_wake(void *context)
{
    return ((fake_t *)context)->wake;
}

/**
 * @brief 记录 READY 输出变化。
 * @param[in] context fake_t。
 * @param[in] ready 目标电平。
 */
static void fake_set_ready(void *context, bool ready)
{
    fake_t *fake = context;

    fake->ready = ready;
}

/**
 * @brief 模拟扫描启动请求。
 * @param[in] context fake_t。
 * @param[in] enable 请求方向。
 * @param[in] deadline_us 截止时间。
 * @return 总是 true。
 */
static bool fake_scan(void *context, bool enable, uint64_t deadline_us)
{
    (void)context;
    (void)enable;
    (void)deadline_us;
    return true;
}

/**
 * @brief 构造 WINDOW_SET UART 记录并喂入 Server 解析器。
 * @param[in,out] server Server 对象。
 * @param[in] id 窗口编号。
 * @param[in] now_us 记录处理时间。
 * @return 解析器结果。
 */
static status_t feed_window(hd21e_server_t *server, uint32_t id, uint64_t now_us)
{
    h21e_record_t request = {
        .type   = H21E_WINDOW_SET,
        .token  = id,
        .length = 13U};
    uint8_t frame[H21E_UART_FRAME_MAX];
    size_t length = 0U;

    for (unsigned int i = 0U; i < 4U; ++i) {
        request.payload[i] = (uint8_t)(id >> (i * 8U));
    }
    request.payload[4]  = 0x07U;
    request.payload[5]  = 0U;
    request.payload[6]  = 0U;
    request.payload[7]  = 0U;
    request.payload[8]  = 0U;
    request.payload[9]  = 0x50U;
    request.payload[10] = 0xC3U;
    request.payload[11] = 0U;
    request.payload[12] = 0U;
    length              = h21e_encode_uart(&request, frame);
    assert(length > 0U);

    status_t result = OK;

    for (size_t i = 0U; i < length; ++i) {
        status_t step = hd21e_server_feed_uart(server, frame[i], now_us);

        if (step != OK) {
            result = step;
        }
    }

    return result;
}

static unsigned installs;
static bool accept_id(j232_identity_t id)
{
    ++installs;
    return id.node == 2U && id.group == 65535U && id.device == 301U;
}

static bool feed_install(h21e_server_t *server, const h21e_record_t *r, h21e_record_t *reply)
{
    const h21e_server_tx_t tx = {.install = accept_id};
    uint8_t bytes[H21E_UART_FRAME_MAX];
    size_t n = h21e_encode_uart(r, bytes);
    for (size_t i = 0; i < n; ++i)
        if (server_receive_uart(server, &tx, bytes[i], reply)) return true;
    return false;
}

static void test_install(void)
{
    h21e_server_t server = {.awake = true};
    h21e_record_t r = {.type = H21E_WINDOW_SET, .token = 77U, .length = J232_ID_BYTES};
    h21e_record_t ack = {0};
    assert(!feed_install(&server, &r, &ack));
    r.type = H21E_INSTALL;
    assert(!feed_install(&server, &r, &ack));
    const j232_identity_t id = {2U, 65535U, 301U};
    j232_id_pack(r.payload, id);
    assert(feed_install(&server, &r, &ack) && feed_install(&server, &r, &ack));
    assert(ack.type == H21E_INSTALLED && ack.token == 77U && ack.length == J232_ID_BYTES);
    assert(!memcmp(r.payload, ack.payload, J232_ID_BYTES) && installs == 1U);
    r.payload[1] = 3U;
    assert(!feed_install(&server, &r, &ack) && installs == 1U);
    uint8_t addr[6];
    for (uint8_t node = 1U; node <= 3U; ++node) {
        j232_address(addr, (j232_identity_t){node, 4660U, 65535U});
        assert(addr[1] == 0x34U && addr[2] == 0x12U && addr[5] == node);
        assert(j232_peer_node(addr, 4660U) == node && !j232_peer_node(addr, 1U));
    }
    j232_address(addr, (j232_identity_t){0U, 4660U, 0U});
    assert(!j232_peer_node(addr, 4660U));
}

/** @brief 执行 Server 角色主机测试。 @return 全部通过时为零。 */
int main(void)
{
    test_install();
    hd21e_server_t server        = {0};
    const hd21e_server_cfg_t cfg = {
        .ctx        = &s_fake,
        .link       = fake_link,
        .available  = fake_available,
        .wake_level = fake_wake,
        .set_ready  = fake_set_ready,
        .scan       = fake_scan};

    memset(&server, 0, sizeof(server));
    memset(&s_fake, 0, sizeof(s_fake));
    s_fake.server    = &server;
    s_fake.available = SERVER_SCAN | SERVER_RX | SERVER_TX;

    assert(hd21e_server_init(&server, &cfg) == OK);
    assert(hd21e_server_start(&server) == OK);
    s_fake.wake = true;
    assert(hd21e_server_step(&server, 1000000U, 4U) == UINT64_MAX);
    assert(s_fake.ready);
    assert(server.core.awake);

    h21e_record_t report = {0};
    assert(feed_window(&server, 7U, 1000100U) == OK);
    assert(hd21e_server_take_report(&server, &report) == OK);
    assert(report.type == H21E_WINDOW_STATE && report.token == 7U &&
           report.payload[5] == 0U && report.payload[1] == 0U && report.payload[0] == 7U);

    assert(hd21e_server_step(&server, 1000200U, 4U) <= UINT64_MAX);
    assert(hd21e_server_take_report(&server, &report) == OK);
    assert(report.type == H21E_WINDOW_STATE && report.payload[5] == 1U);

    uint8_t message[12];
    memset(message, 0x5AU, sizeof(message));
    const hd21e_msg_t msg = {
        .session     = 0x1234U,
        .source      = 1U,
        .destination = 0U,
        .message_id  = 9U,
        .data        = message,
        .length      = (uint16_t)sizeof(message)};

    assert(hd21e_server_send(&server, &msg, 0x1234U, 1100000U) == OK);
    assert(hd21e_server_step(&server, 1000300U, 4U) <= UINT64_MAX);
    assert(s_fake.submits == 1U);
    assert(hd21e_server_take_report(&server, &report) == OK);
    assert(report.type == H21E_TX_RESULT && report.token == 0x1234U);
    assert(report.payload[0] == 0U && report.payload[1] == 1U);

    assert(hd21e_server_try_sleep(&server, 1000400U) == EBUSY);
    s_fake.wake = false;
    assert(hd21e_server_try_sleep(&server, 1000450U) == EBUSY);
    assert(s_fake.ready);
    assert(hd21e_server_step(&server, 1000500U, 4U) <= UINT64_MAX);
    assert(!s_fake.ready);
    assert(hd21e_server_try_sleep(&server, 1000500U) == EBUSY);
    assert(hd21e_server_take_report(&server, &report) == OK);
    assert(report.type == H21E_WINDOW_STATE && report.payload[5] == 2U);
    s_fake.available = SERVER_RX | SERVER_TX;
    assert(hd21e_server_try_sleep(&server, 2000000U) == OK);
    hd21e_server_on_wake_isr(&server, true);
    assert(hd21e_server_try_sleep(&server, 2000001U) == EBUSY);

    hd21e_server_status_t status = {0};
    hd21e_server_get_status(&server, &status);
    assert(status.tx_sent == 1U && status.tx_pending == 0U);
    return 0;
}
