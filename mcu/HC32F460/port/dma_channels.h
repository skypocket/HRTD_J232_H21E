/** @file dma_channels.h @brief ADC 与 USART 共用的 DMA2 通道开关。 */
#ifndef ACQ_DMA_CHANNELS_H
#define ACQ_DMA_CHANNELS_H
#include "hc32_ll.h"
#include "device/os.h"

/** DMA2 的 CH0、CH1 是自链接环，CH2、CH3 未用。将来启用单次通道时须保留冲突检查。
 * DDL 的 DMA_ChCmd 会等其他剩余不超过 10 次的通道关闭，空闲接收环可能永远不再推进。
 * 仅当没有别的单次传输时直接更新 CHEN，防止读改写复活已结束的 TX。
 * 调用者在主循环内开关通道，不能从 ISR 启动传输。 */
static inline int32_t dma2_channel(uint8_t ch, en_functional_state_t state)
{
    const uint32_t mask = 1UL << ch;
    const uint32_t key = os_lock();
    const uint32_t enabled = CM_DMA2->CHEN & DMA_CHEN_CHEN;
    if (enabled & (DMA_CHEN_CHEN_2 | DMA_CHEN_CHEN_3) & ~mask) {
        os_unlock(key);
        return DMA_ChCmd(CM_DMA2, ch, state);
    }
    CM_DMA2->CHEN = state == ENABLE ? enabled | mask : enabled & ~mask;
    const uint32_t actual = CM_DMA2->CHEN & mask;
    os_unlock(key);
    return actual == (state == ENABLE ? mask : 0U) ? LL_OK : LL_ERR;
}
#endif
