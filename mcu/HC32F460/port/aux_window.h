/** @file aux_window.h @brief Timer6 时间戳和 DMA2 环游标换算。 */
#ifndef ACQ_AUX_WINDOW_H
#define ACQ_AUX_WINDOW_H
#include "sampling.h"
enum {
    AUX_RING  = 1024U,
    AUX_TICKS = SAMPLING_TICK_HZ / ACQ_AUX_RATE_HZ
};
_Static_assert(SAMPLING_TICK_HZ % ACQ_AUX_RATE_HZ == 0, "Invalid ADC2 period");
_Static_assert((AUX_RING & (AUX_RING - 1U)) == 0U && (unsigned)AUX_RING > (unsigned)AUX_FRAMES, "Invalid DMA ring");
typedef enum {
    AUX_GAP,
    AUX_WAIT,
    AUX_READY
} aux_result_t;
/**
 * @brief 定位触发前的第一帧，留一帧余量供最后一次 DMA 完成。仅主循环调用。
 * @param[in] start 两个采样定时器的同一启动 tick。 @param[in] fault 故障捕获 tick。
 * @param[in] now 本轮 tick。 @param[in] cursor 下一写入位置，单位为四通道帧。
 * @param[out] index 从定时器启动后算起的帧索引，仅在成功时写入。
 * @return 前窗不足、数据被覆盖或游标失配时返回缺口，后窗不足时等待。
 */
static inline aux_result_t aux_window(uint64_t start, uint64_t fault, uint64_t now, uint32_t cursor, uint64_t *index)
{
    if (fault < start || fault - start <= AUX_PRE * AUX_TICKS || now < start) return AUX_GAP;
    const uint64_t initial  = (fault - start - 1U) / AUX_TICKS - AUX_PRE;
    const uint64_t expected = (now - start) / AUX_TICKS;
    if (expected < initial + AUX_FRAMES + 1U) return AUX_WAIT;
    if (expected >= initial + AUX_RING - 4U || cursor > AUX_RING) return AUX_GAP;
    const uint32_t lag = (uint32_t)(expected + 1U - cursor) & (AUX_RING - 1U);
    if (lag > 2U) return AUX_GAP;
    *index = initial;
    return AUX_READY;
}
#endif
