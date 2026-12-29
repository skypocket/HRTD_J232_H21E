/** @file aux_trigger.h @brief 原速 ADC2 同相位周波差及峰峰值门限。 */
#ifndef J232_AUX_TRIGGER_H
#define J232_AUX_TRIGGER_H
#include "slow_wave.h"
#include "settings.h"

/** @brief 检查最新点与 50 Hz 前一周波同相位点的绝对差，再核对含当前点的一周波峰峰值。
 * @param[in] raw 原速 DMA 环。 @param[in] frame 最新帧下标。
 * @param[in] ch 电场 2 或暂态电流 1。 @param[in] step 突变量。 @param[in] pp 最小峰峰值。
 * @return 两项均通过。 */
static inline bool aux_trip(volatile uint16_t raw[][AUX_CHANNELS], uint32_t frame, uint32_t ch, uint32_t step, uint32_t pp)
{
    const uint32_t cycle = ACQ_AUX_RATE_HZ / 50U;
    const uint32_t a = raw[frame & (AUX_RING - 1U)][ch];
    const uint32_t b = raw[(frame - cycle) & (AUX_RING - 1U)][ch];
    if ((a > b ? a - b : b - a) < step) return false;
    uint32_t low = a;
    uint32_t high = a;
    for (uint32_t i = 1U; i < cycle && high - low < pp; ++i) {
        const uint32_t v = raw[(frame - i) & (AUX_RING - 1U)][ch];
        if (v < low) low = v;
        if (v > high) high = v;
    }
    return high - low >= pp;
}
#endif
