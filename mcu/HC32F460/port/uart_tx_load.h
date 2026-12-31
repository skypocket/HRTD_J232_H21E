#ifndef ACQ_UART_TX_LOAD_H
#define ACQ_UART_TX_LOAD_H
/* HC32F460 DMA2 CH3 专用于 USART1 发送。计数为零会持续搬运。
 * 仅在通道停止时装载单字节块，检查硬件实际采用的地址和计数。
 * 返回装载次数。返回零时禁止启动通道或写首字节。 */
static inline unsigned uart_tx_load(uint32_t src, uint32_t dst, uint16_t count)
{
    if (!count || (CM_DMA2->CHEN & DMA_CHEN_CHEN_3)) return 0U;
    const uint32_t dt = ((uint32_t)count << DMA_DTCTL_CNT_POS) | 1U;
    const uint32_t ctl = DMA_SRC_ADDR_INC | DMA_INT_ENABLE;
    for (unsigned n = 1U; n <= 4U; ++n) {
        CM_DMA2->SAR3 = src;
        CM_DMA2->DAR3 = dst;
        CM_DMA2->DTCTL3 = dt;
        CM_DMA2->CHCTL3 = ctl;
        __DSB();
        const uint32_t seen_src = CM_DMA2->MONSAR3;
        const uint32_t seen_dst = CM_DMA2->MONDAR3;
        const uint32_t seen_dt = CM_DMA2->MONDTCTL3;
        if (seen_src == src && seen_dst == dst && seen_dt == dt && CM_DMA2->CHCTL3 == ctl) return n;
#if defined(ACQ_UART_TX_COMPARE)
        if (seen_src != src || seen_dst != dst) ++uart_tx_test.addr_mismatch;
        if (seen_dt != dt) ++uart_tx_test.count_mismatch;
        if ((seen_dt >> DMA_DTCTL_CNT_POS) == 0U) ++uart_tx_test.zero_count;
#endif
    }
    return 0U;
}
#endif
