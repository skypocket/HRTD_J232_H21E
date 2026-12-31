/** @file uart_tx_bench.h @brief 32 MHz 台架的交替发送对照与独立录波长测。 */
#ifndef ACQ_UART_TX_BENCH_H
#define ACQ_UART_TX_BENCH_H
#include "main.h"
#include "usart.h"
#include "hc32_ll.h"
#include <stddef.h>

/* 与 measure-tx.py 的冻结区读取布局同步。 */
_Static_assert(offsetof(bench_record_t, consumed_fault) == 48U && offsetof(bench_record_t, state) == 56U &&
               offsetof(bench_record_t, samples) == 60U && sizeof(bench_record_t) == 15424U, "bench RAM layout");

enum { TX_BENCH_MAX = 64, TX_BENCH_PERIOD = 20000 };
/* SWD 命令 1 快照，2 首次软触发，3 交替上传，4 独立软触发（仍受死区和未读保护）。 */
static volatile uint32_t tx_command[4] __attribute__((section(".bss.tx_command")));
static volatile uint32_t tx_log[TX_BENCH_MAX + 2][36];
/* 每 32 次主循环采一次，累计微秒按 uint32_t 取差，包含中断及读取时基开销。 */
static uint32_t tx_loops, tx_profile[5];
static volatile uint32_t tx_trace[15] __attribute__((section(".bss.tx_trace")));

static void tx_snapshot(unsigned n, const bench_record_t *r, uint32_t session)
{
    const hd21e_diag_t d = hd21e_f407_diag();
    const board_uart_stats_t u = board_uart_stats();
    sampling_state_t s = {0};
    sampling_get_state(&s);
    const uint32_t values[] = {
        HAL_GetTick(), uart_tx_test.dma, uart_tx_test.irq_frames, uart_tx_test.dma_frames,
        uart_tx_test.errors, uart_tx_test.reloads, uart_tx_test.zero_count,
        uart_tx_test.addr_mismatch, uart_tx_test.count_mismatch, u.tx_aborted, u.errors,
        s.epoch, s.restarts, s.unread, s.fault_count, s.pps_count, (uint32_t)s.frames,
        r->state, r->saved, (uint32_t)r->event_tick, d.first_read, d.first_other,
        d.matched, d.read_miss, d.other_miss, d.send_retries, d.offer_retries,
        d.notice_retries, d.stray, session, (CM_PWC->FCG1 & FCG1_PERIPH_USART3) != 0U,
        SystemCoreClock, s.suppressed, d.notices, (uint32_t)(r->event_tick >> 32), 0x1320ABCDU};
    _Static_assert(sizeof(values) == sizeof(tx_log[0]), "bench layout");
    for (unsigned i = 0U; i < sizeof(values) / sizeof(values[0]); ++i) tx_log[n][i] = values[i];
    const uint32_t trace[] = {
        tx_profile[0], tx_profile[1], tx_profile[2], tx_profile[3], tx_profile[4],
        d.rechecks, d.recheck_hits, d.late_result, d.duplicate_result, d.retry_token,
        d.retry_elapsed_us, d.receipt_elapsed_us, d.miss_token, d.notice_miss, d.query_miss};
    _Static_assert(sizeof(trace) == sizeof(tx_trace), "trace layout");
    for (unsigned i = 0U; i < sizeof(trace) / sizeof(trace[0]); ++i) tx_trace[i] = trace[i];
}

static void uart_tx_bench_step(const bench_record_t *r, uint64_t *announced, uint32_t session)
{
    static uint32_t next, rounds, done;
    const unsigned cmd = tx_command[0];
    if (cmd) {
        if (cmd == 2U && !rounds && !r->consumed_fault && !session)
            (void)sampling_test_trigger(0U, false);
        if (cmd == 4U && !rounds && !session && r->state != BENCH_RECORD_PENDING)
            (void)sampling_test_trigger(r->consumed_fault, false);
        if (cmd == 3U && !rounds && !session && r->state == BENCH_RECORD_COMPLETE &&
            tx_command[1] && tx_command[1] <= TX_BENCH_MAX) {
            done = 0U;
            rounds = tx_command[1];
            next = HAL_GetTick() + 5000U;
            tx_command[2] = next;
            tx_command[3] = 0U;
        }
        tx_snapshot(0U, r, session);
        __DMB();
        tx_command[0] = 0U;
    }
    if (!rounds || (int32_t)(HAL_GetTick() - next) < 0) return;
    if (session || r->state != BENCH_RECORD_COMPLETE || r->consumed_fault != 1U) {
        rounds = 0U;
        tx_command[3] = UINT32_MAX;
        return;
    }
    /* 计数为上轮结束值，模式为本轮起始值。只重发通知，不修改录波及确认状态。 */
    if (done < rounds) {
        if (!uart_tx_select((done ^ (done >> 1)) & 1U)) return;
        *announced = 0U;
    }
    tx_snapshot(done + 1U, r, session);
    __DMB();
    tx_command[3] = done + 1U;
    if (done++ == rounds) rounds = 0U;
    next += TX_BENCH_PERIOD;
}
#endif
