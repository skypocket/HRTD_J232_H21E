/** @file bridge.c @brief 离线串接上位机、双端 SLE、MCU 分块协议和 Flash 替身。 */
#include "hd21e_client.h"
#include "server.h"
#include "transfer.h"
#include "update.h"
#include "rescue.h"
#include "settings.h"
#include "j232_endian.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint8_t test_flash[0x80000];
static hd21e_client_t s_client;
static h21e_server_t s_server;
static transfer_t s_state;
static bench_record_t s_wave;
static uint16_t s_aux[2048];
static h21e_record_t s_down;
static h21e_record_t s_up;
static bool s_received;
static bool s_answered;
static uint32_t s_now = 100U;
static uint32_t s_seq;
static uint32_t peer_generation = 1U;
static uint32_t s_interrupt;
static int s_mode;
static uint32_t s_fail_word;

/** @brief 提供已知相别、计数和五路原码以核对上位机解析。 @param[out] out 诊断区。 */
static void mock_monitor(uint8_t *out)
{
    memset(out, 0, J232_MONITOR_LEN);
    out[0] = 1U;
    out[1] = acq_identity().node;
    out[2] = 15U;
    j232_write_le32(out + 8, 123456U);
    j232_write_le32(out + 44, 1000000U);
    j232_write_le32(out + 48, 12800U);
    for (unsigned i = 0; i < 5U; ++i) j232_write_le16(out + 52U + 2U * i, (uint16_t)(2000U + i));
    memcpy(out + 64, "MCU-test", 8);
    memcpy(out + 96, "SLE-test", 8);
}

/** @brief 模拟扇区擦除和指定地址的中断。 @param[in] address 扇区地址。 @return 模拟操作成功。 */
bool test_erase(uint32_t address)
{
    assert(address >= FW_APP && address <= FW_JOURNAL && !(address % FW_SECTOR));
    if (s_interrupt && address == s_interrupt) {
        s_interrupt = 0U;
        return false;
    }
    memset(test_flash + address, 0xff, FW_SECTOR);
    return true;
}
/** @brief 检查地址和擦除状态。 @param[in] address 对齐地址。 @param[in] value 新数据。 @return 模拟写入成功。 */
bool test_write(uint32_t address, uint32_t value)
{
    assert(address >= FW_APP && address < FW_JOURNAL + FW_SECTOR && j232_read_le32(test_flash + address) == UINT32_MAX);
    if (address == s_fail_word) return false;
    j232_write_le32(test_flash + address, value);
    return true;
}
/** @brief 向实际 Server 重组器提交下行分段。 @param[in] ctx 未用。 @param[in] data 分段。 @param[in] n 字节数。 @return 模拟空口受理。 */
static bool down(void *ctx, const uint8_t *data, size_t n)
{
    (void)ctx;
    s_received = server_receive_value(&s_server, s_now, data, n, &s_down);
    return true;
}
/** @brief 向实际 Client 重组器提交上行分段。 @param[in] ctx 未用。 @param[in] data 分段。 @param[in] n 字节数。 @return 模拟空口受理。 */
static bool up(void *ctx, const uint8_t *data, size_t n)
{
    (void)ctx;
    const h21e_client_rx_t rx = {.data = data, .length = n, .now_us = s_now};
    s_answered                = client_receive_value(&s_client.route, acq_identity().node, peer_generation, &rx, &s_up);
    return true;
}
/** 丢块、重试和传统 CLOSE 都不得误确认首条锁存数据。 */
static void confirm_tests(void)
{
    const transfer_source_t src = {&s_wave, s_aux, 1000000U, mock_monitor, 4376U, false};
    transfer_t state = {0};
    uint8_t p[16] = {0}, reply[160] = {0};
    business_message_t m = {.transaction = 1, .counter = 1, .opcode = J232_GRANT, .body = p, .length = 12};
    j232_write_le32(p, 17);
    j232_write_le32(p + 4, s_wave.consumed_fault);
    j232_write_le32(p + 8, 19456);
    s_wave.event_tick = UINT64_C(0x100000007);
    assert(transfer_handle(&state, &src, 2, 1, &m, reply) == 2 && reply[1] == 1);
    m.opcode = J232_READ;
    for (unsigned i = 0; i < 152; ++i) {
        j232_write_le32(p + 8, (i == 33 ? 0 : i) * 128);
        assert(transfer_handle(&state, &src, 2, 2, &m, reply) == 141 && reply[0] == J232_OK);
    }
    m.opcode = J232_CLOSE;
    m.length = 16;
    j232_write_le32(p + 8, 7);
    j232_write_le32(p + 12, 1);
    assert(transfer_handle(&state, &src, 2, 3, &m, reply) == 1 && reply[0] == J232_DENIED);
    m.opcode = J232_READ;
    m.length = 12;
    j232_write_le32(p + 8, 33 * 128);
    assert(transfer_handle(&state, &src, 2, 4, &m, reply) == 141);
    m.opcode = J232_CLOSE;
    m.length = 16;
    j232_write_le32(p + 8, 7);
    j232_write_le32(p + 12, 2);
    assert(transfer_handle(&state, &src, 2, 5, &m, reply) == 1 && reply[0] == J232_CHANGED);
    j232_write_le32(p + 12, 1);
    for (unsigned i = 0; i < 2; ++i)
        assert(transfer_handle(&state, &src, 2, 6 + i, &m, reply) == 1 && reply[0] == J232_OK);
    assert(!state.id && state.closed_id == 17);
    assert(transfer_handle(&state, &src, 3, 8, &m, reply) == 1 && reply[0] == J232_DENIED);
    m.opcode = J232_GRANT;
    m.length = 12;
    j232_write_le32(p + 8, 19456);
    assert(transfer_handle(&state, &src, 2, 9, &m, reply) == 2);
    m.opcode = J232_CLOSE;
    m.length = 16;
    j232_write_le32(p + 8, 7);
    assert(transfer_handle(&state, &src, 2, 10, &m, reply) == 1 && reply[0] == J232_OK);
    assert(transfer_handle(&state, &src, 2, 10 + J232_IDLE_US, &m, reply) == 1 && reply[0] == J232_DENIED);
    m.opcode = J232_GRANT;
    m.length = 12;
    j232_write_le32(p + 8, 19456);
    assert(transfer_handle(&state, &src, 2, 11 + J232_IDLE_US, &m, reply) == 2);
    m.opcode = J232_CLOSE;
    m.length = 4;
    assert(transfer_handle(&state, &src, 2, 10, &m, reply) == 1 && reply[0] == J232_OK);
    assert(!state.id && !state.closed_id);
    m.length = 16;
    j232_write_le32(p + 8, 7);
    assert(transfer_handle(&state, &src, 2, 11, &m, reply) == 1 && reply[0] == J232_DENIED);
    s_wave.event_tick = 0;
}

/** @brief 覆盖禁止越权、失效记录、任务过期和无效镜像。 */
static void branch_tests(void)
{
    const transfer_source_t src = {&s_wave, s_aux, 1000000U, mock_monitor, 4376U, false};
    transfer_t state            = {0};
    uint8_t p[16]               = {0};
    uint8_t reply[160]          = {0};
    business_message_t m        = {.transaction = 1, .counter = 1, .opcode = J232_READ, .body = p, .length = 12};
    m.opcode = J232_MONITOR;
    assert(transfer_handle(&state, &src, 2, 1, &m, reply) == 1 && reply[0] == J232_INVALID);
    m.length = 0U;
    assert(transfer_handle(&state, &src, 2, 1, &m, reply) == 129 && reply[0] == 0 && reply[3] == 15);
    m.opcode = J232_ECHO;
    assert(transfer_handle(&state, &src, 2, 1, &m, reply) == 1 && reply[0] == J232_INVALID);
    m.length = J232_BLOCK + 1U;
    assert(transfer_handle(&state, &src, 2, 1, &m, reply) == 1 && reply[0] == J232_INVALID);
    m.length = 12U;
    m.opcode = J232_READ;
    j232_write_le32(p, 7);
    j232_write_le32(p + 4, 23);
    assert(transfer_handle(&state, &src, 2, 1, &m, reply) == 1 && reply[0] == J232_DENIED);
    m.opcode = J232_GRANT;
    j232_write_le32(p + 8, 19456);
    assert(transfer_handle(&state, &src, 2, 2, &m, reply) == 2 && reply[0] == 0 && reply[1] == 1);
    m.opcode = J232_ID_SET;
    assert(transfer_handle(&state, &src, 2, 3, &m, reply) == 1 && reply[0] == J232_BUSY);
    m.opcode = J232_SET;
    assert(transfer_handle(&state, &src, 2, 3, &m, reply) == 1 && reply[0] == J232_BUSY);
    m.opcode = J232_ECHO;
    assert(transfer_handle(&state, &src, 2, 3, &m, reply) == 1 && reply[0] == J232_BUSY);
    m.opcode = J232_READ;
    j232_write_le32(p + 8, 0);
    assert(transfer_handle(&state, &src, 3, 3, &m, reply) == 1 && reply[0] == J232_BUSY);
    j232_write_le32(p + 8, UINT32_MAX);
    assert(transfer_handle(&state, &src, 2, 4, &m, reply) == 1 && reply[0] == J232_INVALID);
    j232_write_le32(p + 8, 0);
    ++s_wave.consumed_fault;
    assert(transfer_handle(&state, &src, 2, 5, &m, reply) == 1 && reply[0] == J232_CHANGED);
    --s_wave.consumed_fault;
    assert(transfer_handle(&state, &src, 2, 2 + J232_IDLE_US, &m, reply) == 1 && reply[0] == J232_DENIED);
    uint16_t n = 0;
    j232_write_le32(p + 4, FW_TARGET);
    j232_write_le32(p + 8, FW_SIZE + 1U);
    assert(update_command(J232_BEGIN, p, 16, reply, &n) == J232_BAD_IMAGE);
    j232_write_le32(p + 8, 1152);
    test_flash[FW_TAG_OFFSET] ^= 1U;
    assert(update_command(J232_BEGIN, p, 16, reply, &n) == J232_BAD_IMAGE);
    test_flash[FW_TAG_OFFSET] ^= 1U;
    assert(update_command(J232_BEGIN, p, 16, reply, &n) == J232_OK);
    assert(update_command(J232_SEAL, p, 4, reply, &n) == J232_BAD_IMAGE);
    assert(update_command(J232_RESET, p, 4, reply, &n) == J232_INVALID);
    assert(update_command(J232_WRITE, p, 16, reply, &n) == J232_INVALID);
}
/** @brief 从同一份暂存快照分别模拟中断、回退和确认。 */
static void boot_tests(void)
{
    static uint8_t before[sizeof(test_flash)];
    memcpy(before, test_flash, sizeof(test_flash));
    const j232_identity_t id = acq_identity();
    s_interrupt = FW_BACKUP + FW_SECTOR;
    assert(update_boot());
    assert(memcmp(test_flash + FW_APP, before + FW_APP, FW_SIZE) == 0);
    assert(update_boot() && update_trial());
    assert(update_health(4999, true, true) && update_trial());
    assert(update_health(5000, false, true) && update_trial());
    assert(update_health(29999, true, false) && update_trial());
    assert(!update_health(30000, true, true) && update_trial());
    update_test_reset();
    assert(update_boot() && !update_trial());
    assert(memcmp(test_flash + FW_APP, before + FW_APP, FW_SIZE) == 0);
    assert(!memcmp(test_flash + 0x6a000, before + 0x6a000, 4U * FW_SECTOR));
    memcpy(test_flash, before, sizeof(test_flash));
    s_interrupt = FW_APP + FW_SECTOR;
    assert(update_boot());
    assert(memcmp(test_flash + FW_APP, before + FW_APP, FW_SIZE) == 0);
    assert(!memcmp(test_flash + 0x6a000, before + 0x6a000, 4U * FW_SECTOR));
    memcpy(test_flash, before, sizeof(test_flash));
    test_flash[FW_STAGE + 40] ^= 1;
    assert(update_boot() && memcmp(test_flash + FW_APP, before + FW_APP, FW_SIZE) == 0);
    assert(!memcmp(test_flash + 0x6a000, before + 0x6a000, 4U * FW_SECTOR));
    memcpy(test_flash, before, sizeof(test_flash));
    assert(update_boot());
    assert(!memcmp(test_flash + FW_APP, before + FW_STAGE, j232_read_le32(test_flash + FW_META)));
    assert(update_health(5100, true, true) && !update_trial() && update_boot());
    assert(!memcmp(test_flash + 0x6a000, before + 0x6a000, 4U * FW_SECTOR));
    settings_init();
    assert(j232_id_equal(id, acq_identity()));
    assert(!memcmp(test_flash + FW_APP, before + FW_STAGE, j232_read_le32(test_flash + FW_META)));
}
/** @brief 将下行业务交给 MCU 并通过 Server 回传，指定两块故意破坏 CRC 以验证重传。 */
static void exchange(void)
{
    assert(s_received && s_down.type == H21E_DATA_RX);
    business_message_t msg = {0};
    const uint8_t *p       = s_down.payload;
    assert(business_message_parse(p + 8U, j232_read_le16(p + 6), &msg));
    const transfer_source_t src = {&s_wave, s_aux, 1000000U, mock_monitor, 4376U, false};
    uint8_t result[160]         = {0};
    const uint16_t n            = transfer_handle(&s_state, &src, j232_read_le16(p), s_now, &msg, result);
    /* 单字节用例模拟设备回错数据但 CRC 正确，主机必须独立核对返回正文。 */
    if (msg.opcode == J232_ECHO && msg.length == 1U && n == 2U) result[1] ^= 1U;
    if (msg.opcode == J232_RESET && result[0] == 0U) {
        assert(update_reset_pending());
        boot_tests();
        s_state = (transfer_t){0}; /* 复位后 MCU 丢失旧会话，Client 仍保留路由。 */
        s_mode = 1;
    }
    h21e_record_t tx = {.type = H21E_DATA_TX, .token = ++s_seq};
    j232_write_le32(tx.payload, s_server.window_id);
    j232_write_le16(tx.payload + 4, j232_read_le16(p));
    tx.payload[6] = acq_identity().node;
    j232_write_le16(tx.payload + 8, (uint16_t)s_seq);
    size_t size = 0;
    assert(business_message_encode((uint8_t)(msg.opcode | 128U), msg.transaction, s_seq, result, n, tx.payload + 12, 256, &size));
    j232_write_le16(tx.payload + 10, (uint16_t)size);
    tx.length                  = (uint16_t)(12U + size);
    const h21e_server_tx_t cfg = {.node = acq_identity().node, .now_us = s_now, .worst_us = 1000U, .sender = {.max_value = 80, .submit = up}};
    assert(server_submit_data(&s_server, &cfg, &tx) == H21E_SEND_ACCEPTED);
    assert(s_answered);
    if (identity_pending()) {
        const uint8_t old = acq_identity().node;
        settings_init();
        if (old != acq_identity().node) {
            const h21e_sender_t sender = {.submit = down, .max_value = 80};
            assert(client_set_peer(&s_client.route, old, peer_generation, NULL));
            assert(client_set_peer(&s_client.route, acq_identity().node, ++peer_generation, &sender));
        }
    }
    uint8_t wire[H21E_UART_FRAME_MAX] = {0};
    size                              = h21e_encode_uart(&s_up, wire);
    static bool dropped_confirm;
    if (!dropped_confirm && msg.opcode == J232_CLOSE && msg.length == 16U) {
        dropped_confirm = true;
        wire[size - 1U] ^= 1U; /* 首次完整确认应答损坏，重发应幂等成功。 */
    }
    /* 按操作注入故障，避免新增恢复请求后误伤不可重试的身份切换。 */
    static bool dropped_read, dropped_write;
    if (msg.opcode == J232_READ && !dropped_read) {
        dropped_read = true;
        wire[size - 1U] ^= 1U;
    }
    if (msg.opcode == J232_WRITE && !dropped_write) {
        dropped_write = true;
        wire[size - 1U] ^= 1U;
    }
    printf("AA0001");
    for (size_t i = 0; i < size; ++i) printf("%02X", wire[i]);
    putchar('\n');
    fflush(stdout);
}
static void identity_tests(void)
{
    uint8_t b[J232_ID_SET_BYTES] = {0};
    uint8_t r[J232_ID_STATE];
    const j232_identity_t first = {2, 11, 65535};
    const j232_identity_t second = {3, 12, 201};
    const j232_identity_t factory = acq_identity();
    assert(factory.device && factory.node == 1 && factory.group == 1);
    assert(identity_command(J232_ID_GET, NULL, 0, b) == J232_OK && b[1] == 1);
    assert(identity_command(J232_ID_SET, b, sizeof(b), r) == J232_INVALID);
    j232_id_pack(b + 12, first);
    ++b[8];
    assert(identity_command(J232_ID_SET, b, sizeof(b), r) == J232_CHANGED);
    --b[8];
    assert(identity_command(J232_ID_SET, b, sizeof(b), r) == J232_OK);
    assert(identity_pending() && acq_identity().node == 1U);
    assert(identity_command(J232_ID_SET, b, sizeof(b), r) == J232_OK && j232_read_le32(r + 8) == 1U);
    settings_init();
    assert(!identity_pending() && j232_id_equal(acq_identity(), first));
    memcpy(b, r, sizeof(r));
    j232_id_pack(b + 12, second);
    for (unsigned i = 0; i < 20; i += 4) {
        s_fail_word = 0x70000U + i;
        assert(identity_command(J232_ID_SET, b, sizeof(b), r) == J232_IO);
        settings_init();
        assert(j232_id_equal(acq_identity(), first));
    }
    s_fail_word = 0;
    assert(identity_command(J232_ID_SET, b, sizeof(b), r) == J232_OK);
    settings_init();
    assert(j232_id_equal(acq_identity(), second));
    test_flash[0x70000U + 4U] ^= 1;
    settings_init();
    assert(j232_id_equal(acq_identity(), first));
    assert(test_erase(0x6e000U) && test_erase(0x70000U));
    settings_init();
    assert(j232_id_equal(factory, acq_identity()));
}

/** @brief 验证整组拒绝、提交中断和 CRC 损坏后的参数回退。 */
static void settings_tests(void)
{
    uint8_t buf[J232_SETTINGS_BYTES] = {0};
    assert(settings_command(J232_GET, NULL, 0, buf) == J232_OK);
    assert(setting(CFG_TRIGGER) == 0U && setting(CFG_DEAD) == 10U);
    j232_write_le32(buf + 8, 1U);
    j232_write_le32(buf + 12 + 4 * CFG_LOW, 300U);
    assert(settings_command(J232_SET, buf, sizeof(buf), buf) == J232_INVALID);
    assert(setting(CFG_LOW) == 130U);
    j232_write_le32(buf + 12 + 4 * CFG_LOW, 130U);
    assert(settings_command(J232_SET, buf, 63U, buf) == J232_INVALID);
    j232_write_le32(buf + 12, 7U);
    assert(settings_command(J232_SET, buf, sizeof(buf), buf) == J232_OK);
    settings_init();
    assert(setting(CFG_DEAD) == 7U);
    j232_write_le32(buf + 12, 8U);
    s_fail_word = 0x6c000U + 64U;
    assert(settings_command(J232_SET, buf, sizeof(buf), buf) == J232_IO);
    s_fail_word = 0U;
    settings_init();
    assert(setting(CFG_DEAD) == 7U);
    assert(settings_command(J232_SET, buf, sizeof(buf), buf) == J232_OK);
    settings_init();
    assert(setting(CFG_DEAD) == 8U);
    test_flash[0x6c000U + 8U] ^= 1U;
    settings_init();
    assert(setting(CFG_DEAD) == 7U);
    assert(settings_command(J232_GET, NULL, 0, buf) == J232_OK);
    j232_write_le32(buf + 8, 3U);
    assert(settings_command(J232_SET, buf, sizeof(buf), buf) == J232_OK);
    settings_init();
    assert(setting(CFG_DEAD) == 10U);
}

static void resume_tests(void)
{
    uint8_t p[8 + J232_BLOCK] = {0};
    uint8_t reply[17];
    uint16_t n;
    uint8_t begin[16];
    j232_write_le32(begin, 111);
    j232_write_le32(begin + 4, FW_TARGET);
    j232_write_le32(begin + 8, FW_SECTOR * 2U);
    j232_write_le32(begin + 12, 123456);
    assert(update_command(J232_BEGIN, begin, sizeof(begin), reply, &n) == J232_OK && !j232_read_le32(reply));
    j232_write_le32(p, 111);
    for (unsigned i = 0; i < FW_SECTOR + J232_BLOCK; i += J232_BLOCK) {
        j232_write_le32(p + 4, i);
        assert(update_command(J232_WRITE, p, sizeof(p), reply, &n) == J232_OK);
    }
    update_test_reset();
    j232_write_le32(begin, 222);
    assert(update_command(J232_BEGIN, begin, sizeof(begin), reply, &n) == J232_OK);
    assert(j232_read_le32(reply) == FW_SECTOR + J232_BLOCK);
    assert(update_command(J232_WRITE, p, sizeof(p), reply, &n) == J232_DENIED);
    j232_write_le32(p, 222);
    j232_write_le32(p + 4, FW_SECTOR + J232_BLOCK);
    s_fail_word = FW_STAGE + FW_SECTOR + J232_BLOCK + 4U;
    assert(update_command(J232_WRITE, p, sizeof(p), reply, &n) == J232_IO);
    s_fail_word = 0;
    update_test_reset();
    assert(update_command(J232_BEGIN, begin, sizeof(begin), reply, &n) == J232_OK);
    assert(j232_read_le32(reply) == FW_SECTOR);
    test_flash[FW_STAGE + 1] ^= 1U;
    update_test_reset();
    assert(update_command(J232_BEGIN, begin, sizeof(begin), reply, &n) == J232_OK && !j232_read_le32(reply));
    j232_write_le32(p + 4, 0);
    assert(update_command(J232_WRITE, p, sizeof(p), reply, &n) == J232_OK);
    begin[12] ^= 1U;
    assert(update_command(J232_BEGIN, begin, sizeof(begin), reply, &n) == J232_OK && !j232_read_le32(reply));
    update_test_reset();
}

/* 用实际 Boot 裸帧接收器对接 Windows 客户端，模拟 APP 和备份均无效。 */
static void rescue_exchange(const char *line)
{
    static rescue_t state;
    if (!state.active) {
        update_test_reset();
        memset(test_flash + FW_APP, 0xff, FW_META + FW_SECTOR - FW_APP);
        assert(!update_boot());
        update_rescue_mode(false);
    }
    h21e_record_t out;
    bool ready = false;
    for (size_t i = 0; line[i] && line[i] != '\n' && line[i] != '\r'; i += 2U) {
        char hex[3] = {line[i], line[i + 1], 0};
        if (rescue_byte(&state, (uint8_t)strtoul(hex, NULL, 16), &out)) ready = true;
    }
    if (ready) {
        uint8_t wire[H21E_UART_FRAME_MAX];
        const size_t n = h21e_encode_uart(&out, wire);
        for (size_t i = 0; i < n; ++i) printf("%02X", wire[i]);
        if (update_reset_pending()) {
            const j232_identity_t id = acq_identity();
            update_test_reset();
            static uint8_t committed[sizeof(test_flash)];
            memcpy(committed, test_flash, sizeof(test_flash));
            assert(update_boot() && update_trial());
            assert(!update_boot()); /* 无备份且试运行失败，保持救援模式。 */
            memcpy(test_flash, committed, sizeof(test_flash));
            assert(update_boot() && update_trial());
            assert(update_health(5100, false, false) && update_trial());
            assert(update_health(5300, true, false) && !update_trial());
            assert(update_boot());
            settings_init();
            assert(j232_id_equal(id, acq_identity()));
        }
    }
    putchar('\n');
    fflush(stdout);
}

/** 首条通知回执丢失也不能阻塞 600 ms 后的目录查询。 */
static void transfer_timing_tests(void)
{
    const uint64_t now = UINT64_C(0x100000000);
    io_due_t notice, query, other;
    assert(transfer_tx_plan(J232_OFFER, false, true, true, now, &notice) == RADIO_RETRY_NOTICE);
    assert(transfer_tx_plan(J232_OFFER, true, true, true, now + 600000U, &query) == RADIO_RETRY_OFFER);
    assert(notice.finish_by_us < query.not_before_us);
    assert(notice.not_before_us == now + 20000U && notice.finish_by_us == now + 180000U);
    assert(query.not_before_us == now + 601500U && query.finish_by_us == now + 780000U);
    assert(transfer_tx_plan(J232_OFFER, true, false, true, now, &other) == RADIO_RETRY_NONE);
    assert(transfer_tx_plan(J232_READ, true, true, true, now, &other) == RADIO_RETRY_READ);
    assert(other.not_before_us == now + 1500U && other.finish_by_us == now + 180000U);
    assert(transfer_tx_plan(J232_CLOSE, true, true, true, now, &other) == RADIO_RETRY_NONE);
    assert(other.not_before_us == now && other.finish_by_us == now + 800000U);
}

/** @brief 使用标准输入输出与上位机测试进程交互，不接触串口。 @return 所有断言通过时为零。 */
int main(void)
{
    memset(test_flash, 0xff, sizeof(test_flash));
    j232_write_le32(test_flash + FW_TAG_OFFSET, FW_ICG);
    j232_write_le32(test_flash + FW_APP, 0x20008000U);
    j232_write_le32(test_flash + FW_APP + 4, FW_APP + 0x441U);
    j232_write_le32(test_flash + FW_APP + FW_TAG_OFFSET, FW_TARGET);
    j232_write_le32(test_flash + FW_APP + FW_TAG_OFFSET + 4U, FW_APP);
    j232_write_le32(test_flash + FW_APP + FW_TAG_OFFSET + 8U, FW_ABI);
    s_wave.state          = BENCH_RECORD_COMPLETE;
    s_wave.saved          = BENCH_RECORD_FRAMES;
    s_wave.consumed_fault = 23U;
    for (size_t i = 0; i < BENCH_RECORD_FRAMES; ++i) s_wave.samples[i] = (uint16_t)(i % 4096U);
    for (size_t i = 0; i < 2048; ++i) s_aux[i] = (uint16_t)i;
    settings_init();
    identity_tests();
    settings_tests();
    transfer_timing_tests();
    confirm_tests();
    branch_tests();
    resume_tests();
    assert(hd21e_client_init(&s_client, NULL) == OK && hd21e_client_start(&s_client) == OK);
    const h21e_sender_t sender = {.submit = down, .max_value = 80};
    assert(client_set_peer(&s_client.route, 1, 1, &sender));
    h21e_record_t report = {0};
    server_set_ready(&s_server, true, &report);
    h21e_record_t window = {.type = H21E_WINDOW_SET, .token = 1, .length = 13};
    j232_write_le32(window.payload, 1);
    window.payload[4] = SERVER_RX | SERVER_TX;
    j232_write_le32(window.payload + 9, J232_IDLE_US);
    server_set_window(&s_server, &window, 0, &report);
    assert(server_poll_window(&s_server, s_now, window.payload[4], &report));
    char line[600] = {0};
    while (fgets(line, sizeof(line), stdin)) {
        if (line[2] == '4') {
            rescue_exchange(line);
            continue;
        }
        s_received = false;
        s_answered = false;
        s_now += 1000U;
        /* 与采集端一致，长测在双向窗口到期前申请下一个窗口。 */
        if (s_now + 500000U >= s_server.closed) {
            j232_write_le32(window.payload, ++window.token);
            server_set_window(&s_server, &window, s_now, &report);
            assert(server_poll_window(&s_server, s_now, window.payload[4], &report));
        }
        for (size_t i = 0; line[i] && line[i] != '\n' && line[i] != '\r'; i += 2U) {
            char hex[3] = {line[i], line[i + 1], 0};
            assert(hd21e_client_feed_uart(&s_client, (uint8_t)strtoul(hex, NULL, 16), s_now) == OK);
        }
        assert(hd21e_client_take_report(&s_client, &report) == OK && report.payload[0] == 0);
        exchange();
    }
    return s_mode || s_seq < 160U ? 0 : 1;
}
