/** @file slow_wave.h @brief ADC2 电场及工频电流的抗混叠抽取和跨圈前窗。 */
#ifndef J232_SLOW_WAVE_H
#define J232_SLOW_WAVE_H
#include "aux_window.h"
enum {
    SLOW_DIV = 8U,
    SLOW_RATE = ACQ_AUX_RATE_HZ / SLOW_DIV,
    SLOW_TICKS = AUX_TICKS * SLOW_DIV,
    SLOW_HALF = 40U,
    SLOW_RING = 640U,
    SLOW_FIRST = SLOW_HALF / SLOW_DIV
};
typedef struct {
    uint16_t samples[SLOW_RING][2]; /**< 两路共用抽取相位，按全局慢帧号寻址。 */
    uint64_t next; /**< 下一慢帧的零基序号。 */
    uint64_t first; /**< 本段仍连续有效的第一慢帧。 */
} slow_wave_t;

/** @brief 81 抽头对称 Hamming 窗低通，截止 450 Hz，Q15 和为 32768。
 * @param[in] raw DMA 环。 @param[in] center 以滤波中心而非计算完成时刻标记样本。
 * @param[in] ch ADC2 通道号。 @return 饱和到 12 位的滤波结果。 */
static inline uint16_t slow_filter(volatile uint16_t raw[][AUX_CHANNELS], uint32_t center, uint32_t ch)
{
    static const int16_t h[] = {12, 16, 20, 25, 29, 34, 38, 39, 39, 34, 25, 11, -10, -36, -68, -104, -143, -183, -219, -249, -269, -275, -262, -228, -170, -85, 27, 167, 331, 518, 723, 941, 1164, 1386, 1599, 1794, 1966, 2108, 2213, 2277, 2298};
    int32_t sum = h[SLOW_HALF] * (int32_t)raw[center & (AUX_RING - 1U)][ch];
    for (uint32_t i = 0U; i < SLOW_HALF; ++i) {
        const uint32_t a = (center - SLOW_HALF + i) & (AUX_RING - 1U);
        const uint32_t b = (center + SLOW_HALF - i) & (AUX_RING - 1U);
        sum += h[i] * ((int32_t)raw[a][ch] + raw[b][ch]);
    }
    if (sum <= 0) return 0U;
    if (sum >= 4095 * 32768) return 4095U;
    return (uint16_t)((sum + 16384) / 32768);
}

/** @brief 只处理有完整前后滤波窗的点。主循环独占，迟到时丢弃不连续历史。
 * @param[in,out] s 慢环。 @param[in] raw DMA 环。 @param[in] ready 已确认完整的扫描帧数。 */
static inline void slow_push(slow_wave_t *s, volatile uint16_t raw[][AUX_CHANNELS], uint64_t ready)
{
    if (ready < 2U * SLOW_HALF + SLOW_DIV) return;
    const uint64_t end = (ready - SLOW_HALF) / SLOW_DIV;
    if (!s->next) s->first = s->next = SLOW_FIRST;
    if (end > s->next + 64U) s->first = s->next = end - 1U;
    while (s->next < end) {
        const uint32_t center = ((uint32_t)s->next + 1U) * SLOW_DIV - 1U;
        uint16_t *row = s->samples[s->next % SLOW_RING];
        row[0] = slow_filter(raw, center, 2U);
        row[1] = slow_filter(raw, center, 3U);
        ++s->next;
    }
    if (s->next - s->first > SLOW_RING) s->first = s->next - SLOW_RING;
}

/** @brief 将两路慢样本写到交织记录的第 2、3 列。 @param[in] s 慢环。
 * @param[in] elapsed 故障相对采样起点的 tick。 @param[out] dst 已保存快通道的交织记录。
 * @return 等待、成功或不可补齐的缺口。 */
static inline aux_result_t slow_copy(const slow_wave_t *s, uint64_t elapsed, uint16_t *dst)
{
    if (elapsed <= (AUX_PRE + SLOW_FIRST) * SLOW_TICKS) return AUX_GAP;
    const uint64_t begin = (elapsed - 1U) / SLOW_TICKS - AUX_PRE;
    if (begin < s->first) return AUX_GAP;
    if (begin + AUX_FRAMES > s->next) return AUX_WAIT;
    uint32_t pos = (uint32_t)(begin % SLOW_RING);
    for (uint32_t i = 0U; i < AUX_FRAMES; ++i) {
        const uint16_t *row = s->samples[pos];
        if (++pos == SLOW_RING) pos = 0U;
        dst[i * AUX_CHANNELS + 2U] = row[0];
        dst[i * AUX_CHANNELS + 3U] = row[1];
    }
    return AUX_READY;
}
#endif
