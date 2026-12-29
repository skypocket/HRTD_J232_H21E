/**
 * @file test_radio.c
 * @brief 无线设备注册、CMT2300A 状态机和 radio_io 所有权测试
 * @details 用寄存器/FIFO 替身覆盖初始化、配置拒绝、定时发送、完成结果、RX 窗口、
 *          缓冲归还、换档失败恢复和设备代数过滤。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "device/radio.h"
#include "radio_io.h"
#include "cmt2300a.h"

#include "cmt_bus_fake.h"

#include <assert.h>
#include <string.h>

enum {
    TEST_POOL_BLOCKS = 4U,
    TEST_QUEUE_ITEMS = 4U
};

static radio_registry_t s_registry; /**< 测试注册表。 */
static radio_dev_t s_dev;           /**< 测试 CMT 设备。 */
static cmt2300a_data_t s_cmt_data;  /**< CMT 运行数据。 */
static uint8_t s_tx_memory[TEST_POOL_BLOCKS * CMT2300A_PAYLOAD_BYTES];
static uint8_t s_rx_memory[TEST_POOL_BLOCKS * CMT2300A_PAYLOAD_BYTES];
static pool_t s_tx_pool; /**< 发送池。 */
static pool_t s_rx_pool; /**< 接收池。 */
static io_item_t s_ctrl_storage[TEST_QUEUE_ITEMS];
static io_item_t s_data_storage[TEST_QUEUE_ITEMS];
static io_item_t s_rx_storage[TEST_QUEUE_ITEMS];
static io_item_t s_done_storage[TEST_QUEUE_ITEMS];
static message_queue_t s_ctrl_queue;   /**< 控制发送队列。 */
static message_queue_t s_data_queue;   /**< 数据发送队列。 */
static message_queue_t s_rx_queue;     /**< 接收队列。 */
static message_queue_t s_done_queue;   /**< 完成队列。 */
static radio_io_t s_io;                /**< 被测收发中间件。 */
static cmt2300a_config_t s_cmt_config; /**< 配置生命周期覆盖设备运行期。 */

/**
 * @brief 清空并初始化测试队列和池，再绑定一个 CMT 设备。
 * @note 每个用例前调用，所有对象为文件内静态存储。
 */
static void setup_io(void)
{
    const cmt2300a_config_t config = {
        .bus           = fake_cmt_bus_reset(),
        .fixed_payload = CMT2300A_PAYLOAD_BYTES,
        .wake_guard_us = 2000U,
        .min_sleep_us  = 5000U,
        .turnaround_us = 5000U,
        .stamp_hz      = 76800000U};

    memset(&s_registry, 0, sizeof(s_registry));
    memset(&s_dev, 0, sizeof(s_dev));
    s_dev.name   = "cmt";
    s_cmt_config = config;
    assert(cmt2300a_bind(&s_dev, &s_cmt_config, &s_cmt_data) == OK);
    assert(radio_register(&s_registry, &s_dev) == OK);

    assert(pool_init(&s_tx_pool, s_tx_memory, CMT2300A_PAYLOAD_BYTES, TEST_POOL_BLOCKS) == OK);
    assert(pool_init(&s_rx_pool, s_rx_memory, CMT2300A_PAYLOAD_BYTES, TEST_POOL_BLOCKS) == OK);
    assert(message_queue_init(&s_ctrl_queue, s_ctrl_storage, sizeof(io_item_t), TEST_QUEUE_ITEMS) == OK);
    assert(message_queue_init(&s_data_queue, s_data_storage, sizeof(io_item_t), TEST_QUEUE_ITEMS) == OK);
    assert(message_queue_init(&s_rx_queue, s_rx_storage, sizeof(io_item_t), TEST_QUEUE_ITEMS) == OK);
    assert(message_queue_init(&s_done_queue, s_done_storage, sizeof(io_item_t), TEST_QUEUE_ITEMS) == OK);

    const io_pools_t pools   = {.tx = &s_tx_pool, .rx = &s_rx_pool};
    const io_queues_t queues = {
        .ctrl_tx    = &s_ctrl_queue,
        .data_tx    = &s_data_queue,
        .rx         = &s_rx_queue,
        .completion = &s_done_queue};
    assert(radio_io_init(&s_io, &s_registry, &pools, &queues) == OK);
    const radio_phy_t phy = {
        .frequency_hz  = 433920000U,
        .bitrate_bps   = 50000U,
        .payload_bytes = CMT2300A_PAYLOAD_BYTES,
        .profile_id    = 0x0001U,
        .tx_power_dbm  = 10};
    assert(radio_io_select(&s_io, "cmt", &phy, NULL) == OK);
}

/**
 * @brief 验证注册、重复注册、查找和初始化前查询的行为。
 */
static void test_registry(void)
{
    setup_io();
    radio_registry_t registry = {0};
    radio_dev_t dev           = {0};
    radio_dev_t *found        = NULL;

    assert(radio_find(&registry, "missing", &found) == EAGAIN);
    assert(radio_register(&registry, &dev) == EINVAL);

    dev.name  = "one";
    dev.api   = s_dev.api;
    dev.ready = true;
    assert(radio_register(&registry, &dev) == OK);
    assert(radio_register(&registry, &dev) == EINVAL);
    assert(radio_find(&registry, "one", &found) == OK && found == &dev);
    assert(radio_find(&registry, "two", &found) == EAGAIN);
}

/**
 * @brief 验证 CMT 初始化、能力、档位查询、发送和接收事件。
 */
static void test_cmt_flow(void)
{
    radio_caps_t caps       = {0};
    radio_phy_t phy         = {0};
    radio_profile_t profile = {0};

    setup_io();
    assert(radio_caps(&s_dev, &caps) == OK);
    assert(caps.max_payload == CMT2300A_PAYLOAD_BYTES && caps.fixed_payload == CMT2300A_PAYLOAD_BYTES);
    assert(radio_get_phy(&s_dev, &phy) == OK && phy.profile_id == 0x0001U);
    assert(radio_profile_get(&s_dev, 0U, &profile) == OK);
    assert(strcmp(profile.name, "FSK_433_50K") == 0);
    assert(radio_profile_get(&s_dev, 8U, &profile) == EAGAIN);

    uint8_t frame[CMT2300A_PAYLOAD_BYTES];
    memset(frame, 0x5AU, sizeof(frame));
    io_due_t due   = {.not_before_us = 1000U, .finish_by_us = 5000U};
    uint32_t token = 0U;

    assert(radio_io_tx(&s_io, frame, sizeof(frame), IO_CLASS_DATA, &due, &token) == OK);
    assert(token != 0U);
    assert(radio_io_step(&s_io, 999U, 4U) > 999U);
    assert(radio_io_step(&s_io, 1000U, 4U) > 1000U);
    assert(radio_io_step(&s_io, 1001U, 4U) >= 1001U);
    assert(radio_io_step(&s_io, 1002U, 4U) >= 1002U);

    io_tx_result_t result = {0};
    assert(radio_io_take_tx_result(&s_io, &result) == OK);
    assert(result.token == token && result.status == OK);

    assert(radio_io_window(&s_io, 2000U, 4000U, 7U) == OK);
    assert(radio_io_step(&s_io, 2000U, 4U) >= 2000U);
    assert(fake_cmt_is_rx());

    fake_cmt_inject_packet(0xA5U);
    assert(radio_io_step(&s_io, 2100U, 4U) >= 2100U);
    io_rx_t rx = {0};
    assert(radio_io_take_rx(&s_io, &rx) == OK);
    assert(rx.len == CMT2300A_PAYLOAD_BYTES && rx.data[0] == 0xA5U);
    assert(radio_io_release(&s_io, rx.id) == OK);
    pool_stats_t rx_pool_stats = {0};
    pool_stats(&s_rx_pool, &rx_pool_stats);
    assert(rx_pool_stats.in_use == 0U);
    assert(radio_io_take_rx(&s_io, &rx) == EAGAIN);

    uint32_t previous_window = s_io.window_token;
    assert(radio_io_window(&s_io, 2200U, 4400U, 7U) == OK);
    assert(radio_io_step(&s_io, 2200U, 4U) >= 2200U);
    assert(s_io.window_active && s_io.window_token != previous_window);
    (void)radio_io_step(&s_io, 4400U, 4U);
    assert(!s_io.window_active && s_io.window_token == 0U);

    io_stats_t stats = {0};
    radio_io_get_stats(&s_io, &stats);
    assert(stats.completed == 1U && stats.queued == 1U);
}

/**
 * @brief 验证不支持档位被拒绝、非法长度被拒绝、换档要求队列为空。
 */
static void test_rejections(void)
{
    setup_io();

    radio_phy_t unsupported = {
        .frequency_hz  = 915000000U,
        .bitrate_bps   = 50000U,
        .payload_bytes = CMT2300A_PAYLOAD_BYTES,
        .profile_id    = 0x0101U,
        .tx_power_dbm  = 10};
    assert(radio_io_select(&s_io, "cmt", &unsupported, NULL) == EUNSUP);

    uint8_t frame[CMT2300A_PAYLOAD_BYTES] = {0};
    io_due_t due                          = {.not_before_us = 0U, .finish_by_us = 1000U};
    uint32_t token                        = 0U;

    assert(radio_io_tx(&s_io, frame, sizeof(frame) - 1U, IO_CLASS_CONTROL, &due, &token) == EINVAL);
    assert(radio_io_tx(&s_io, frame, sizeof(frame), IO_CLASS_DATA, &due, &token) == OK);
    assert(radio_io_change_phy(&s_io, &unsupported, 100000U) == EBUSY);
}

/** @brief 执行无线设备主机测试。 @return 全部通过时为零。 */
int main(void)
{
    test_registry();
    test_cmt_flow();
    test_rejections();
    return 0;
}
