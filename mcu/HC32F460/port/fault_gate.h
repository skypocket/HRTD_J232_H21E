/** @file fault_gate.h @brief 单条录波锁存，单核下由调用者保护读写。 */
#ifndef ACQ_FAULT_GATE_H
#define ACQ_FAULT_GATE_H
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint64_t ready_tick; /**< 在触发时固定死区，不受运行中改参影响。 */
    uint32_t suppressed;
    bool unread;
} fault_gate_t;

static inline bool fault_gate_take(volatile fault_gate_t *g, uint64_t tick, uint64_t hold)
{
    if (g->unread || tick < g->ready_tick) {
        if (g->suppressed != UINT32_MAX) ++g->suppressed;
        return false;
    }
    g->ready_tick = tick + hold;
    g->unread = true;
    return true;
}
#endif
