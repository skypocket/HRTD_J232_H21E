/** @file test_aux_window.c @brief ADC2 硬件捕获时标与 DMA 回绕的无硬件测试。 */
#include "aux_window.h"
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
    return 0;
}
