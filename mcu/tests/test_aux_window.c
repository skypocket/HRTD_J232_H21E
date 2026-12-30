/** @file test_aux_window.c @brief ADC2 硬件捕获时标与 DMA 回绕的无硬件测试。 */
#include "aux_trigger.h"
#include <math.h>
#include <assert.h>
/** @brief 测试准备期、跨圈定位、延迟、丢失和前后窗边界。 @return 通过为 0。 */
int main(void)
{
    const uint64_t start = UINT64_C(0x1ffff0000);
    const uint64_t fault = start + 1025U * AUX_TICKS;
    const uint64_t now   = start + 1410U * AUX_TICKS;
    uint64_t index       = 123U;
    assert(aux_window(start, start - 1U, now, 0U, &index) == AUX_GAP);
    assert(aux_window(start, start + 128U * AUX_TICKS, now, 0U, &index) == AUX_GAP);
    assert(aux_window(start, fault, now - 2U * AUX_TICKS, 384U, &index) == AUX_WAIT);
    assert(index == 123U);
    assert(aux_window(start, fault, now, 386U, &index) == AUX_READY && index == 896U);
    assert(aux_window(start, fault + 1U, now, 386U, &index) == AUX_READY && index == 897U);
    assert(aux_window(start, fault, now, 389U, &index) == AUX_GAP);
    assert(aux_window(start, fault, now, 1025U, &index) == AUX_GAP);
    assert(aux_window(start, fault, now + 1024U * AUX_TICKS, 386U, &index) == AUX_GAP);
    assert(aux_window(start, start + 129U * AUX_TICKS, start + 513U * AUX_TICKS, 512U, &index) == AUX_READY && index == 0U);
    static volatile uint16_t raw[AUX_RING][AUX_CHANNELS];
    assert(!aux_trip(raw, 1025U, 1U, 80U, 20U));
    raw[1][1] = 90U;
    assert(aux_trip(raw, 1025U, 1U, 80U, 20U));
    assert(!aux_trip(raw, 1025U, 1U, 80U, 100U));
    raw[769][1] = 95U;
    assert(!aux_trip(raw, 1025U, 1U, 80U, 20U));
    static slow_wave_t s;
    static uint16_t saved[AUX_FRAMES * AUX_CHANNELS];
    for (uint32_t k = 0; k < 7000; ++k) {
        const uint32_t row = k % AUX_RING;
        raw[row][2] = (uint16_t)lround(2048.0 + 1000.0 * sin(6.28318530718 * (k + 1) / 256.0));
        raw[row][3] = (uint16_t)lround(2048.0 + 1000.0 * sin(6.28318530718 * (k + 1) * 31.0 / 256.0));
        slow_push(&s, raw, k + 1U);
        if (k == 2000) assert(slow_copy(&s, 200U * SLOW_TICKS, saved) == AUX_WAIT);
    }
    assert(slow_copy(&s, 133U * SLOW_TICKS, saved) == AUX_GAP);
    assert(slow_copy(&s, 448U * SLOW_TICKS, saved) == AUX_READY);
    for (uint32_t i = 0; i < AUX_FRAMES; ++i) {
        assert(saved[4*i] == 0 && saved[4*i+1] == 0);
        assert(fabs(saved[4*i+2] - (2048.0 + 1000.0 * sin(6.28318530718 * i / 32.0))) < 2.0);
        assert(fabs(saved[4*i+3] - 2048.0) < 3.0);
    }
    /* 大帧号下从慢环尾部复制，覆盖 32 位溢出与物理回卷。 */
    const uint64_t begin = (UINT64_C(1) << 32) + 300U;
    s.first = begin;
    s.next = begin + AUX_FRAMES;
    for (uint32_t i = 0; i < AUX_FRAMES; ++i) s.samples[(begin + i) % SLOW_RING][0] = (uint16_t)i;
    assert(slow_copy(&s, (begin + AUX_PRE) * SLOW_TICKS + 1U, saved) == AUX_READY);
    for (uint32_t i = 0; i < AUX_FRAMES; ++i) assert(saved[i * AUX_CHANNELS + 2U] == i);
    s.first = 230U;
    s.next = 870U;
    slow_push(&s, raw, 9000);
    assert(slow_copy(&s, 448U * SLOW_TICKS, saved) == AUX_GAP);
    return 0;
}
