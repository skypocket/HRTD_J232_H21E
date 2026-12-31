/** @file power_components.h @brief 仅 32 MHz 分项台架使用，外设试验互斥。 */
#ifndef ACQ_POWER_COMPONENTS_H
#define ACQ_POWER_COMPONENTS_H
#include "dma_channels.h"

/* 每一档从复位起步，不依赖上一次试验的门控或 DMA 状态。 */
enum {
    PM_DMA1_GATE = 40, PM_DMA2_GATE, PM_AOS_GATE, PM_TIM1_GATE, PM_TIM2_GATE,
    PM_TIM3_GATE, PM_ADC1_GATE, PM_ADC2_GATE, PM_USART1_GATE, PM_USART3_GATE,
    PM_TIMER1 = 50, PM_TIMER3, PM_CONVERT1, PM_CONVERT2, PM_BOTH_NO_DMA,
    PM_BOTH_NO_PGA, PM_DUAL_TIMER,
    PM_RATE = 60, PM_UART_IDLE = 70, PM_TX_IRQ = 80, PM_TX_DMA = 90,
    PM_TX_FIXED = 100, PM_RX_DMA = 110, PM_RX_IRQ = 120, PM_UART_DMA_IDLE = 130,
    PM_PAIR_IDLE = 140, PM_PAIR_IRQ = 150, PM_PAIR_DMA = 160
};
static const uint32_t s_rates[] = {12800U, 25600U, 125000U, 250000U, 500000U, 1000000U};
static const uint32_t s_bauds[] = {9600U, 115200U, 460800U, 1000000U};
static volatile uint32_t s_remaining;
static volatile uint8_t s_pattern = 0x55U;
static uint8_t s_rx_data[1024];
static stc_dma_llp_descriptor_t s_link __attribute__((aligned(32)));

static bool component_valid(uint32_t mode)
{
    return (mode >= PM_DMA1_GATE && mode <= PM_DUAL_TIMER) ||
           (mode >= PM_RATE && mode < PM_RATE + 6U) ||
           (mode >= PM_UART_IDLE && mode < PM_PAIR_DMA + 4U && mode % 10U < 4U);
}

static void component_gate(uint32_t mode)
{
    if (mode == PM_DMA1_GATE) FCG_Fcg0PeriphClockCmd(FCG0_PERIPH_DMA1, ENABLE);
    if (mode == PM_DMA2_GATE) FCG_Fcg0PeriphClockCmd(FCG0_PERIPH_DMA2, ENABLE);
    if (mode == PM_AOS_GATE) FCG_Fcg0PeriphClockCmd(FCG0_PERIPH_AOS, ENABLE);
    if (mode == PM_TIM1_GATE) FCG_Fcg2PeriphClockCmd(FCG2_PERIPH_TMR6_1, ENABLE);
    if (mode == PM_TIM2_GATE) FCG_Fcg2PeriphClockCmd(FCG2_PERIPH_TMR6_2, ENABLE);
    if (mode == PM_TIM3_GATE) FCG_Fcg2PeriphClockCmd(FCG2_PERIPH_TMR6_3, ENABLE);
    if (mode == PM_ADC1_GATE) FCG_Fcg3PeriphClockCmd(FCG3_PERIPH_ADC1, ENABLE);
    if (mode == PM_ADC2_GATE) FCG_Fcg3PeriphClockCmd(FCG3_PERIPH_ADC2, ENABLE);
    if (mode == PM_USART1_GATE) FCG_Fcg1PeriphClockCmd(FCG1_PERIPH_USART1, ENABLE);
    if (mode == PM_USART3_GATE) FCG_Fcg1PeriphClockCmd(FCG1_PERIPH_USART3, ENABLE);
}

/* 对照档保留两个 ADC 的配置。停触发、停搬运分别比较；无 DMA 时不产出录波。 */
static void component_adc(uint32_t mode)
{
    TMR6_Stop(CM_TMR6_1);
    TMR6_Stop(CM_TMR6_3);
    HAL_Delay(1U);
    if (mode == PM_TIMER1 || mode == PM_DUAL_TIMER) ADC_TriggerCmd(CM_ADC1, ADC_SEQ_A, DISABLE);
    if (mode == PM_TIMER3 || mode == PM_DUAL_TIMER) ADC_TriggerCmd(CM_ADC2, ADC_SEQ_A, DISABLE);
    if (mode == PM_CONVERT1 || mode == PM_BOTH_NO_DMA) {
        if (DMA_ChCmd(CM_DMA1, DMA_CH0, DISABLE) != LL_OK) Error_Handler();
    }
    if (mode == PM_CONVERT2 || mode == PM_BOTH_NO_DMA) {
        if (DMA_ChCmd(CM_DMA2, DMA_CH0, DISABLE) != LL_OK) Error_Handler();
    }
    if (mode == PM_BOTH_NO_PGA) ADC_PGA_Cmd(CM_ADC1, ADC_PGA1, DISABLE);
    if (mode >= PM_RATE) {
        const uint32_t rate = s_rates[mode - PM_RATE];
        TMR6_SetPeriodValue(CM_TMR6_1, TMR6_PERIOD_REG_A, SAMPLING_TICK_HZ / rate - 1U);
        s_power.rate = rate;
    }
    TMR6_SetCountValue(CM_TMR6_1, 0U);
    TMR6_SetCountValue(CM_TMR6_3, 0U);
    if (mode != PM_TIMER3 && mode != PM_CONVERT2) TMR6_Start(CM_TMR6_1);
    if (mode != PM_TIMER1 && mode != PM_CONVERT1) TMR6_Start(CM_TMR6_3);
}

static void component_tx_irq(void)
{
    CM_USART3->TDR = s_pattern;
    if (s_power_mode < PM_PAIR_IDLE) ++s_power.primary;
    if (s_power_mode / 10U == PM_TX_FIXED / 10U && --s_remaining == 0U) CM_USART3->CR1 &= ~USART_INT_TX_EMPTY;
}
static void component_rx_irq(void)
{
    if (CM_USART3->RDR != s_pattern) ++s_power.errors;
    ++s_power.aux;
}

static void component_uart_dma(bool rx, bool idle)
{
    FCG_Fcg0PeriphClockCmd(FCG0_PERIPH_DMA2 | FCG0_PERIPH_AOS, ENABLE);
    DMA_Cmd(CM_DMA2, ENABLE);
    AOS_SetTriggerEventSrc(AOS_DMA2_1, rx ? EVT_SRC_USART3_RI : EVT_SRC_USART3_TI);
    const stc_dma_init_t cfg = {
        .u32SrcAddr = rx ? (uint32_t)&CM_USART3->RDR : (uint32_t)&s_pattern,
        .u32DestAddr = rx ? (uint32_t)s_rx_data : (uint32_t)&CM_USART3->TDR,
        .u32TransCount = sizeof(s_rx_data), .u32BlockSize = 1U, .u32DataWidth = DMA_DATAWIDTH_8BIT,
        .u32DestAddrInc = rx ? DMA_DEST_ADDR_INC : 0U};
    const stc_dma_llp_init_t llp = {.u32State = DMA_LLP_ENABLE, .u32Mode = DMA_LLP_WAIT, .u32Addr = (uint32_t)&s_link};
    s_link = (stc_dma_llp_descriptor_t){
        .SARx = cfg.u32SrcAddr, .DARx = cfg.u32DestAddr, .DTCTLx = (sizeof(s_rx_data) << DMA_DTCTL_CNT_POS) | 1U,
        .LLPx = llp.u32Addr, .CHCTLx = DMA_DATAWIDTH_8BIT | cfg.u32DestAddrInc | DMA_LLP_ENABLE};
    __DMB();
    if (DMA_Init(CM_DMA2, DMA_CH1, &cfg) != LL_OK || DMA_LlpInit(CM_DMA2, DMA_CH1, &llp) != LL_OK ||
        dma2_channel(DMA_CH1, idle ? DISABLE : ENABLE) != LL_OK) Error_Handler();
}

static void component_uart(uint32_t mode)
{
    if (mode >= PM_PAIR_IDLE) mode -= PM_PAIR_IDLE - PM_UART_IDLE;
    const uint32_t group = mode - mode % 10U;
    const bool rx = group == PM_RX_DMA || group == PM_RX_IRQ;
    FCG_Fcg1PeriphClockCmd(FCG1_PERIPH_USART3, ENABLE);
    GPIO_SetFunc(GPIO_PORT_C, GPIO_PIN_07, GPIO_FUNC_32);
    GPIO_SetFunc(GPIO_PORT_C, GPIO_PIN_08, GPIO_FUNC_33);
    stc_usart_uart_init_t cfg = {0};
    (void)USART_UART_StructInit(&cfg);
    cfg.u32Baudrate = s_bauds[mode % 10U];
    if (USART_UART_Init(CM_USART3, &cfg, NULL) != LL_OK) Error_Handler();
    if (group == PM_TX_IRQ || group == PM_TX_FIXED || group == PM_RX_IRQ) {
        const stc_irq_signin_config_t irq = {
            .enIntSrc = rx ? INT_SRC_USART3_RI : INT_SRC_USART3_TI, .enIRQn = INT005_IRQn,
            .pfnCallback = rx ? component_rx_irq : component_tx_irq};
        if (INTC_IrqSignIn(&irq) != LL_OK) Error_Handler();
        NVIC_SetPriority(INT005_IRQn, 4U);
        NVIC_EnableIRQ(INT005_IRQn);
    }
    /* TI 事件在未使能 CPU 空中断时也能触发 DMA，待机基线必须关通道。 */
    if (group == PM_TX_DMA || group == PM_RX_DMA || group == PM_UART_DMA_IDLE) {
        component_uart_dma(rx, group == PM_UART_DMA_IDLE);
    }
    USART_FuncCmd(CM_USART3, USART_TX | USART_RX, ENABLE);
    if (rx) USART_FuncCmd(CM_USART3, USART_INT_RX, ENABLE);
    if (group == PM_TX_DMA || group == PM_TX_IRQ) {
        USART_FuncCmd(CM_USART3, USART_INT_TX_EMPTY, ENABLE);
        /* 先写首字节，产生第一个发送空事件。 */
        CM_USART3->TDR = s_pattern;
    }
}

static void component_uart_tick(uint32_t mode)
{
    const uint32_t group = mode - mode % 10U;
    if (group == PM_TX_FIXED && s_power.ticks % 10U == 0U) {
        if (s_remaining) ++s_power.errors;
        s_remaining = 3U;
        CM_USART3->CR1 |= USART_INT_TX_EMPTY;
        CM_USART3->TDR = s_pattern;
        ++s_power.primary;
    }
    if (group == PM_TX_DMA || group == PM_RX_DMA || group == PM_UART_DMA_IDLE) {
        const uint32_t left = CM_DMA2->MONDTCTL1 >> DMA_DTCTL_CNT_POS;
        if (left != s_power.last_aux) ++s_power.aux;
        s_power.last_aux = left;
        if (DMA_GetErrStatus(CM_DMA2, DMA_FLAG_TRANS_ERR_CH1 | DMA_FLAG_REQ_ERR_CH1)) ++s_power.errors;
    }
    if (CM_USART3->SR & (USART_FLAG_OVERRUN | USART_FLAG_FRAME_ERR | USART_FLAG_PARITY_ERR)) ++s_power.errors;
}
#endif
