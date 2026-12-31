/* Reproduce a stale DMA2 CH3 monitor after a descriptor write. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

static struct {
    uint32_t CHEN, SAR3, DAR3, DTCTL3, CHCTL3, MONSAR3, MONDAR3, MONDTCTL3;
} regs;
#define CM_DMA2 (&regs)
#define DMA_CHEN_CHEN_3 8U
#define DMA_DTCTL_CNT_POS 16U
#define DMA_SRC_ADDR_INC 1U
#define DMA_INT_ENABLE 0x1000U

static unsigned writes, stale, wrong_addr, wrong_dest, wrong_control;
static void commit(void)
{
    ++writes;
    regs.MONSAR3 = regs.SAR3 + wrong_addr;
    regs.MONDAR3 = regs.DAR3 + wrong_dest;
    regs.CHCTL3 ^= wrong_control;
    regs.MONDTCTL3 = writes <= stale ? 1U : regs.DTCTL3;
}
#define __DSB() commit()
#include "uart_tx_load.h"

int main(void)
{
    regs.CHEN = 3U;
    stale = 1U;
    assert(uart_tx_load(0x20000101U, 0x40000000U, 176U) == 2U);
    assert(regs.MONDTCTL3 == ((176U << 16) | 1U));
    assert(regs.CHEN == 3U);
    writes = 0U;
    stale = 100U;
    assert(!uart_tx_load(1U, 2U, 24U));
    assert(writes == 4U);
    stale = 0U;
    wrong_addr = 1U;
    assert(!uart_tx_load(1U, 2U, 24U));
    wrong_addr = 0U;
    wrong_dest = 1U;
    assert(!uart_tx_load(1U, 2U, 24U));
    wrong_dest = 0U;
    wrong_control = 1U;
    assert(!uart_tx_load(1U, 2U, 24U));
    wrong_control = 0U;
    assert(uart_tx_load(1U, 2U, 279U) == 1U);
    assert(regs.MONDTCTL3 == ((279U << 16) | 1U));
    writes = 0U;
    assert(!uart_tx_load(1U, 2U, 0U));
    regs.CHEN |= DMA_CHEN_CHEN_3;
    assert(!uart_tx_load(1U, 2U, 24U));
    assert(!writes);
    puts("USART1 TX DMA descriptor tests passed");
}
