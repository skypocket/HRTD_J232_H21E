/**
 * @file bench_record.c
 * @brief 外部故障输入的内存录波
 * @details 前后窗点数固定，时长由采样率决定。按触发时标与首点时标定位。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "bench_record.h"
#include "sampling.h"

enum {
    COPY_BUDGET  = SAMPLING_HALF_FRAMES,
    SAMPLE_TICKS = SAMPLING_TICKS_PER_FRAME
};

/**
 * @brief 计算硬件事件后的第一个样本并保留此前的前窗。
 * @param[in,out] record 台架 RAM 对象，写入候选录波的元数据。
 * @param[in] state 同一次采样状态快照。
 */
static void begin_record(bench_record_t *record, const sampling_state_t *state)
{
    record->event_tick    = state->fault_tick;
    record->epoch         = state->epoch;
    record->saved         = 0U;
    record->first_frame   = 0U;
    record->first_tick    = 0U;
    record->trigger_frame = 0U;
    record->state         = BENCH_RECORD_GAP;

    if (state->epoch == 0U || state->fault_tick < state->first_tick) {
        return;
    }

    uint64_t elapsed = state->fault_tick - state->first_tick;
    uint64_t frame   = elapsed / SAMPLE_TICKS + (elapsed % SAMPLE_TICKS != 0U);

    if (frame < BENCH_RECORD_PRE_FRAMES || frame > (record_frame_t)-1 - BENCH_RECORD_POST_FRAMES) {
        return;
    }

    record->trigger_frame = (record_frame_t)frame;
    record->first_frame   = (record_frame_t)frame - BENCH_RECORD_PRE_FRAMES;
    record->first_tick    = state->first_tick + (uint64_t)record->first_frame * SAMPLE_TICKS;
    record->state         = BENCH_RECORD_PENDING;
}

/**
 * @brief 边到边冻结连续样本，发现纪元重启或环覆盖立即保留缺帧状态。
 * @param[in,out] record 当前活动录波。
 * @param[in] state 当前采样状态。
 */
static void copy_record(bench_record_t *record, const sampling_state_t *state)
{
    if (state->epoch != record->epoch || state->restarts != record->restart_at_trigger) {
        record->state = BENCH_RECORD_GAP;
        return;
    }

#ifdef HC32F460
    const record_frame_t source = record->first_frame + record->saved;
    if (source >= state->frames) return;
    uint32_t count = BENCH_RECORD_FRAMES - record->saved;
    if (count > COPY_BUDGET) count = COPY_BUDGET;
    if (count > state->frames - source) count = (uint32_t)(state->frames - source);
    if (!sampling_read_block(record->epoch, source, count, &record->samples[record->saved])) {
        record->state = BENCH_RECORD_GAP;
        return;
    }
    record->saved += count;
#else
    for (uint32_t i = 0U; i < COPY_BUDGET && record->saved < BENCH_RECORD_FRAMES; ++i) {
        uint32_t source = record->first_frame + record->saved;

        if (source >= state->frames) {
            break;
        }

        if (!sampling_read(record->epoch, source, &record->samples[record->saved])) {
            record->state = BENCH_RECORD_GAP;
            return;
        }

        ++record->saved;
    }
#endif

    if (record->saved == BENCH_RECORD_FRAMES) {
        record->state = BENCH_RECORD_COMPLETE;
    }
}

/**
 * @brief 活动记录优先，捕获积压只保留最近一次并统计跳过数量。
 * @param[in,out] record 台架录波对象。
 */
void bench_record_service(bench_record_t *record)
{
    sampling_state_t state = {0};

    sampling_get_state(&state);
    uint32_t new_events = state.fault_count - record->consumed_fault;

    if (new_events != 0U) {
        record->consumed_fault = state.fault_count;
        if (record->state == BENCH_RECORD_PENDING) {
            record->skipped_events += new_events;
        } else {
            record->skipped_events += new_events - 1U;
            record->restart_at_trigger = state.restarts;
            begin_record(record, &state);
        }
    }

#if defined(HC32F460) && ACQ_ADC_RATE_HZ == 1000000
    /* 1 MS/s 每 256 us 就发布一块。一次追赶至多八块，逐块核验实时 DMA 游标。
     * 尚未发布的后窗留给下一轮，避免忙等而阻塞无线和 ADC2。 */
    const unsigned blocks = 8U;
#else
    const unsigned blocks = 1U;
#endif
    for (unsigned i = 0; i < blocks && record->state == BENCH_RECORD_PENDING; ++i) {
        const uint32_t saved = record->saved;
        copy_record(record, &state);
        if (saved == record->saved) break;
    }
}
