/**
 * @file test_acq.c
 * @brief 采集侧台架录波与通信边界测试
 * @details 使用采样事件替身验证 app/protocol 的独立行为。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "bench_record.h"
#ifdef HC32F460
#include "fault_gate.h"
#endif
#include "cmt_frame.h"
#include "sampling.h"
#include "slot.h"
#include "status_led.h"
#include "pool.h"
#include "message_queue.h"

#include <assert.h>
#include <string.h>

enum {
    TEST_SAMPLE_MASK = 4095U,
    TEST_PERIOD      = SAMPLING_TICKS_PER_FRAME,
    TEST_TRIGGER     = 3000U
};

static sampling_state_t s_sampling; /**< 测试替身维护的当前硬件快照。 */
/** @brief 向录波应用供给确定性样本计数及故障捕获。 @param[out] state 状态快照。 */
void sampling_get_state(sampling_state_t *state)
{
    *state = s_sampling;
}

/**
 * @brief 以样本的低十二位模拟 ADC 数据，便于检验首尾帧。
 * @param[in] epoch 录波纪元。
 * @param[in] frame 本地样本编号。
 * @param[out] sample 成功时写入确定性测试样本。
 * @return 当前纪元已提交时为 true。
 */
bool sampling_read(uint32_t epoch, record_frame_t frame, uint16_t *sample)
{
    if (epoch != s_sampling.epoch || frame >= s_sampling.frames) {
        return false;
    }

    *sample = (uint16_t)(frame & TEST_SAMPLE_MASK);
    return true;
}

#ifdef HC32F460
bool sampling_read_block(uint32_t epoch, uint64_t frame, uint32_t count, uint16_t *out)
{
    assert(count && count <= SAMPLING_HALF_FRAMES);
    for (uint32_t i = 0U; i < count; ++i) {
        if (!sampling_read(epoch, frame + i, out + i)) return false;
    }
    return true;
}
#endif

/** @brief 验证帧长极限、首末分片及 CRC 坏帧隔离。 */
static void test_cmt(void)
{
    const cmt_address_t addr = {.session = 0x1234U, .message_id = 0x5678U, .source = 0U, .destination = 255U};
    uint8_t message[CMT_MESSAGE_MAX];
    uint8_t frame[CMT_FRAME_SIZE];
    cmt_fragment_t decoded = {0};

    memset(message, 0xA5, sizeof(message));
    assert(cmt_encode_frame(&addr, message, 46U, 0U, frame));
    assert(frame[0] == 0xD0U && frame[3] == 0x34U && frame[4] == 0x12U);
    assert(frame[56] == 0U && frame[57] == 0U);
    assert(cmt_decode_frame(frame, &decoded));
    assert(decoded.count == 1U && decoded.length == 46U);
    assert(memcmp(decoded.data, message, decoded.length) == 0);

    assert(cmt_encode_frame(&addr, message, sizeof(message), 5U, frame));
    assert(cmt_decode_frame(frame, &decoded));
    assert(decoded.count == 6U && decoded.index == 5U && decoded.length == 16U);
    assert(!cmt_encode_frame(&addr, message, sizeof(message), 6U, frame));
    frame[13] ^= 1U;
    assert(!cmt_decode_frame(frame, &decoded));
}

/** @brief 验证三节点槽、失锁、漏收计划、快传边界和换向时间。 */
static void test_slot(void)
{
    const slot_plan_t plan = {.round = 42U, .mode = SLOT_MODE_UPLOAD, .mask = 1U, .valid = true, .upload_authorized = true};

    assert(slot_action(1U, true, 42U, 49999U, NULL) == SLOT_NONE);
    assert(slot_action(1U, true, 42U, 50000U, NULL) == SLOT_UPLINK);
    assert(slot_action(1U, true, 42U, 200000U, NULL) == SLOT_NONE);
    assert(slot_action(2U, true, 42U, 250000U, NULL) == SLOT_UPLINK);
    assert(slot_action(3U, true, 42U, 450000U, NULL) == SLOT_UPLINK);
    assert(slot_action(3U, true, 42U, 650000U, NULL) == SLOT_PLAN_RX);
    assert(slot_action(3U, true, 42U, 700000U, NULL) == SLOT_NONE);
    assert(slot_action(1U, false, 42U, 710000U, &plan) == SLOT_NONE);
    assert(slot_action(1U, true, 43U, 710000U, &plan) == SLOT_NONE);
    assert(slot_action(2U, true, 42U, 710000U, &plan) == SLOT_NONE);
    assert(slot_action(1U, true, 42U, 710000U, &plan) == SLOT_UPLOAD_TX);
    assert(slot_action(1U, true, 42U, 880000U, &plan) == SLOT_NONE);
    assert(slot_action(1U, true, 42U, 890000U, &plan) == SLOT_UPLOAD_ACK_RX);
    assert(slot_action(1U, true, 42U, 940000U, &plan) == SLOT_NONE);
}

/**
 * @brief 验证设计版时隙 API 的初始化、PPS 安装、计划安装和窗口计算。
 * @note 使用 A 节点配置和固定 50 ms 发送间隔，覆盖失锁与复位。
 */
static void test_slot_api(void)
{
    const slot_cfg_t cfg = {
        .entries = {
            {50U, 200U, 1U, true},
            {250U, 400U, 2U, true},
            {450U, 600U, 3U, true}},
        .tx_frame_gap_ms = 50U,
        .node            = 1U};
    slot_t slot           = {0};
    radio_window_t window = {0};
    timing_epoch_t epoch  = {
        .time_domain = 2U, .second = 42U, .pps_tick = 123U, .pps_mono_us = 1000000U, .tick_hz = 76800000U, .phase_valid = true, .second_valid = true, .quality = 1U};

    assert(slot_init(&slot, &cfg) == OK);
    assert(slot_plan(&slot, 1000000U, &window) == ETIME);
    assert(slot_update_pps(&slot, &epoch) == OK);
    assert(slot_plan(&slot, 1001000U, &window) == OK);
    assert(window.start_us == 1050000U && window.end_us == 1200000U);

    const downlink_plan_t command = {
        .second = 42U, .mode = SLOT_MODE_COMMAND, .listen_mask = 1U, .valid = true};
    assert(slot_apply_downlink_plan(&slot, &command) == OK);
    assert(slot_plan(&slot, 1720000U, &window) == OK);
    assert(window.start_us == 1720000U && window.end_us == 1940000U);
    assert(slot_allow_tx(&slot, IO_CLASS_CONTROL, 1060000U, 1000U));
    assert(!slot_allow_tx(&slot, IO_CLASS_CONTROL, 1210000U, 1000U));

    const downlink_plan_t old = {
        .second = 41U, .mode = SLOT_MODE_COMMAND, .listen_mask = 1U, .valid = true};
    assert(slot_apply_downlink_plan(&slot, &old) == ETIME);
    epoch.phase_valid = false;
    assert(slot_update_pps(&slot, &epoch) == OK);
    assert(slot_plan(&slot, 1060000U, &window) == ETIME);
    slot_reset(&slot);
    assert(slot_plan(&slot, 1060000U, &window) == ETIME);
}

/** @brief 验证不足一周期的事件定位、前后窗完整性和采样中断处理。 */
static void test_record(void)
{
    bench_record_t record = {0};

    s_sampling.epoch       = 1U;
    s_sampling.first_tick  = 100U;
    s_sampling.fault_count = 1U;
    s_sampling.fault_tick  = s_sampling.first_tick + TEST_TRIGGER * TEST_PERIOD - 1U;
#if defined(HC32F460) && ACQ_ADC_RATE_HZ == 1000000
    s_sampling.frames      = TEST_TRIGGER;
#else
    s_sampling.frames      = TEST_TRIGGER + BENCH_RECORD_POST_FRAMES;
#endif

    bench_record_service(&record);
#if defined(HC32F460) && ACQ_ADC_RATE_HZ == 1000000
    assert(record.state == BENCH_RECORD_PENDING && record.saved == 2048U);
    /* 已发布数据只够再取两整块和一部分。不得越过游标或在后窗未齐时忙等。 */
    s_sampling.frames = record.first_frame + 2700U;
    bench_record_service(&record);
    assert(record.state == BENCH_RECORD_PENDING && record.saved == 2700U);
    bench_record_service(&record);
    assert(record.saved == 2700U);
    s_sampling.frames = TEST_TRIGGER + BENCH_RECORD_POST_FRAMES;
#else
    assert(record.state == BENCH_RECORD_PENDING && record.saved == 256U);
#endif
    assert(record.event_tick == s_sampling.fault_tick && record.trigger_frame == TEST_TRIGGER);
    for (size_t i = 0U; i < BENCH_RECORD_FRAMES / 256U; ++i) {
        bench_record_service(&record);
    }

    assert(record.state == BENCH_RECORD_COMPLETE && record.saved == BENCH_RECORD_FRAMES);
    assert(record.samples[0] == 440U);
    assert(record.samples[BENCH_RECORD_PRE_FRAMES] == TEST_TRIGGER);
    assert(record.samples[BENCH_RECORD_FRAMES - 1U] == ((s_sampling.frames - 1U) & TEST_SAMPLE_MASK));
    ++s_sampling.fault_count;
    bench_record_service(&record);
    ++s_sampling.restarts;
    bench_record_service(&record);
    assert(record.state == BENCH_RECORD_GAP);
#ifdef HC32F460
    /* 触发点在旧计数边界之前，后窗必须可以跨过 2^32。 */
    const uint64_t boundary = UINT64_C(1) << 32;
    s_sampling.fault_tick = s_sampling.first_tick + (boundary - 100U) * TEST_PERIOD;
    s_sampling.frames = boundary + BENCH_RECORD_POST_FRAMES;
    ++s_sampling.fault_count;
    for (unsigned i = 0; i < 32; ++i) bench_record_service(&record);
    assert(record.state == BENCH_RECORD_COMPLETE && record.saved == BENCH_RECORD_FRAMES);
    assert(record.samples[BENCH_RECORD_PRE_FRAMES + 100U] == 0U);
    s_sampling.fault_tick += (uint64_t)TEST_PERIOD * 10000U;
    s_sampling.frames += 10000U;
    ++s_sampling.fault_count;
    for (unsigned i = 0; i < 32; ++i) bench_record_service(&record);
    assert(record.state == BENCH_RECORD_COMPLETE && record.trigger_frame == boundary + 9900U);
#endif
}

/**
 * @brief 回收排空测试项，验证回调确实在临界区外收到完整项。
 * @param[in] item 被移除的队列项。
 * @param[in] arg 保存累计数量的上下文。
 */
static void count_dropped(const void *item, void *arg)
{
    const uint16_t *id = item;
    uint32_t *count    = arg;

    assert(*id <= 1U);
    ++*count;
}

/** @brief 验证池所有权经 FIFO 转交，覆盖满池、满队列、回绕、排空和统计。 */
static void test_queue_and_pool(void)
{
    message_queue_t queue             = {0};
    message_queue_stats_t queue_stats = {0};
    pool_t pool                       = {0};
    pool_stats_t pool_stats_snapshot  = {0};
    uint16_t queue_storage[2];
    uint8_t storage[2][16];
    uint16_t id      = UINT16_MAX;
    void *data       = NULL;
    uint32_t dropped = 0U;

    assert(message_queue_init(&queue, queue_storage, sizeof(id), 2U) == OK);
    assert(pool_init(&pool, storage, sizeof(storage[0]), 2U) == OK);
    assert(pool_take(&pool, &id, &data) == OK && id == 0U && data == storage[0]);
    assert(message_queue_put(&queue, &id) == OK);
    assert(pool_take(&pool, &id, &data) == OK && id == 1U && data == storage[1]);
    assert(message_queue_put(&queue, &id) == OK);
    assert(pool_take(&pool, &id, &data) == EBUSY && id == 1U && data == storage[1]);
    assert(message_queue_put(&queue, &id) == EBUSY);
    message_queue_count(&queue, &dropped);
    assert(dropped == 2U);
    assert(message_queue_get(&queue, &id) == OK && id == 0U);
    assert(pool_ptr(&pool, id) == storage[0]);
    assert(pool_put(&pool, id) == OK);
    assert(pool_put(&pool, id) == EBUSY && pool_ptr(&pool, id) == NULL);
    assert(pool_take(&pool, &id, &data) == OK && id == 0U);
    assert(message_queue_put(&queue, &id) == OK);
    assert(message_queue_get(&queue, &id) == OK && id == 1U);
    assert(pool_put(&pool, id) == OK);
    assert(message_queue_get(&queue, &id) == OK && id == 0U);
    assert(pool_put(&pool, id) == OK);

    uint16_t drain_items[2] = {0U, 1U};
    dropped                 = 0U;
    assert(message_queue_put(&queue, &drain_items[0]) == OK);
    assert(message_queue_put(&queue, &drain_items[1]) == OK);
    assert(message_queue_drain(&queue, count_dropped, &dropped) == OK);
    assert(dropped == 2U && message_queue_get(&queue, &id) == EAGAIN);

    message_queue_stats(&queue, &queue_stats);
    assert(queue_stats.capacity == 2U && queue_stats.used == 0U &&
           queue_stats.high_water == 2U && queue_stats.full_count == 1U);
    pool_stats(&pool, &pool_stats_snapshot);
    assert(pool_stats_snapshot.capacity == 2U && pool_stats_snapshot.in_use == 0U &&
           pool_stats_snapshot.high_water == 2U && pool_stats_snapshot.bad_return_count == 1U);
    assert(message_queue_init(&queue, queue_storage, sizeof(id), 2U) == OK);
    assert(message_queue_init(NULL, queue_storage, sizeof(id), 2U) == EINVAL);
    assert(pool_init(&pool, storage, 0U, 2U) == EINVAL);
}

/** @brief 验证 PPS 首沿锚定、计数回绕、失锁通知和覆盖后的重新布防要求。 */
static void test_wired_pps(void)
{
    const wired_pps_timing_t clock = {.tick_hz = 1000000U, .tolerance = 2000U};
    wired_pps_t pps                = {0};
    wired_pps_capture_t capture    = {.count = UINT32_MAX, .now_tick = 100000U};
    timing_epoch_t epoch           = {.second = 9U};
    assert(wired_pps_arm(&pps, &capture, clock, 7U, 50U) == OK);
    assert(wired_pps_take_epoch(&pps, &capture, &epoch) == EAGAIN && epoch.second == 9U);

    capture = (wired_pps_capture_t){.count = 0U, .capture_tick = 1200000U, .now_tick = 1200100U};
    assert(wired_pps_take_epoch(&pps, &capture, &epoch) == EAGAIN);
    capture = (wired_pps_capture_t){.count = 1U, .capture_tick = 2200000U, .now_tick = 2200100U};
    assert(wired_pps_take_epoch(&pps, &capture, &epoch) == OK);
    assert(epoch.second == 51U && epoch.time_domain == 7U && epoch.phase_valid && epoch.second_valid);
    assert(epoch.pps_mono_us == 2200000U && epoch.pps_tick == 2200000U);
    assert(wired_pps_take_epoch(&pps, &capture, &epoch) == EAGAIN);

    capture.now_tick = 3202001U;
    assert(wired_pps_take_epoch(&pps, &capture, &epoch) == OK);
    assert(!epoch.phase_valid && !epoch.second_valid);
    assert(wired_pps_take_epoch(&pps, &capture, &epoch) == EAGAIN);
    assert(wired_pps_arm(&pps, &capture, clock, 7U, 60U) == OK);
    ++capture.overruns;
    assert(wired_pps_take_epoch(&pps, &capture, &epoch) == EAGAIN && !pps.armed);
}

/** @brief 验证灯型优先级、启动与采样超时、恢复和跨节拍回绕。 */
static void test_status_led(void)
{
    status_led_t led         = {0};
    status_led_input_t input = {0};
    status_led_init(&led, UINT32_MAX - 1500U);
    assert(!status_led_step(&led, &input, 498U) && led.mode == STATUS_LED_STARTING);
    assert(status_led_step(&led, &input, 499U) && led.mode == STATUS_LED_SAMPLE_LOST);
    assert(!status_led_step(&led, &input, 624U));

    input.epoch  = 1U;
    input.frames = 256U;
    assert(status_led_step(&led, &input, 700U) && led.mode == STATUS_LED_RADIO_DOWN);
    assert(!status_led_step(&led, &input, 800U));
    input.frames += 256U;
    assert(status_led_step(&led, &input, 940U));
    assert(!status_led_step(&led, &input, 1180U));

    input.radio_link = true;
    input.frames += 256U;
    assert(status_led_step(&led, &input, 1200U) && led.mode == STATUS_LED_PPS_WAIT);
    assert(status_led_step(&led, &input, 1440U));
    assert(status_led_step(&led, &input, 1680U));
    input.pps_locked = true;
    input.frames += 256U;
    assert(status_led_step(&led, &input, 1690U) && led.mode == STATUS_LED_NORMAL);
    assert(!status_led_step(&led, &input, 1930U));
    assert(status_led_step(&led, &input, 2190U) && led.mode == STATUS_LED_SAMPLE_LOST);

    ++input.epoch;
    assert(status_led_step(&led, &input, 2200U) && led.mode == STATUS_LED_NORMAL);
}

/** @brief 执行采样、状态灯、时隙与中间件主机断言。 @return 全部通过时为零。 */
int main(void)
{
    test_status_led();
    test_wired_pps();
    test_cmt();
    test_slot();
    test_slot_api();
    test_record();
#ifdef HC32F460
    fault_gate_t g = {0};
    assert(fault_gate_take(&g, 100, 20));
    assert(!fault_gate_take(&g, 110, 20));
    assert(!fault_gate_take(&g, 130, 20)); /* 死区先到，未确认。 */
    assert(g.ready_tick == 120 && g.suppressed == 2);
    g.unread = false;
    assert(fault_gate_take(&g, 131, 20));
    g.unread = false;
    assert(!fault_gate_take(&g, 150, 20)); /* 先确认，死区尚未结束。 */
    assert(fault_gate_take(&g, 151, 20) && g.suppressed == 3);
    g.suppressed = UINT32_MAX;
    assert(!fault_gate_take(&g, 152, 20) && g.suppressed == UINT32_MAX);
#endif
    test_queue_and_pool();
    return 0;
}
