/** @file power_matrix.h @brief 仅供 32 / 64 MHz 独立功耗台架，从 board.c 引入。 */
#ifndef ACQ_POWER_MATRIX_H
#define ACQ_POWER_MATRIX_H
#include "sampling.h"
#include "settings.h"

#if (ACQ_SYSCLK_MHZ != 64 && ACQ_SYSCLK_MHZ != 32) || ACQ_OTA || ACQ_LOW_POWER || ACQ_IDLE_WFI || ACQ_BENCH_BOOST
#error "Power matrix requires standalone 32/64 MHz Debug"
#endif

/* 复位后只接受一次 SWD SRAM 选择。选项 0x100 为 HRC，0x200 开启 Flash Cache。 */
enum {
    PM_HRC = 1, PM_HRC_PLL, PM_HRC_XTAL, PM_XTAL, PM_XTAL_PLL, PM_HALF, PM_HALF_PLL,
    PM_IDLE = 10, PM_UART, PM_DMA, PM_TIMERS, PM_ADC, PM_GATES,
    PM_PAUSED, PM_PRIMARY, PM_AUX, PM_BOTH, PM_BUSY, PM_NO_TICK, PM_UART_GATE, PM_NO_PGA,
    PM_APP = 30, PM_APP_SLEEP, PM_INTERNAL = 0x100, PM_CACHE = 0x200
};
typedef struct {
    uint32_t state, request, hrc, hclk, sys, stable, div, pll, cache, rate, periph;
    uint32_t ticks, primary, aux, errors, last_primary, last_aux;
} power_matrix_t;
static volatile power_matrix_t s_power;
static uint32_t s_power_mode;

#if ACQ_SYSCLK_MHZ == 32
#include "power_components.h"
#else
static bool component_valid(uint32_t mode)
{
    (void)mode;
    return false;
}
#endif

bool board_power_idle(void)
{
    return s_power_mode == PM_APP_SLEEP;
}

static void power_clock_init(void)
{
    SystemCoreClockUpdate();
    s_power.hrc = HRC_VALUE;
    s_power.state = 0x504D0001U;
    while (!s_power.request) __NOP();
    const uint32_t request = s_power.request;
    s_power.state = 0x504D0002U;
    const uint32_t mode = request & 0xffU;
    s_power_mode = mode;
    if (request > 0x3ffU || !mode || (mode > PM_HALF_PLL && mode < PM_IDLE) ||
        (mode > PM_NO_PGA && mode != PM_APP && mode != PM_APP_SLEEP && !component_valid(mode)) || (mode < PM_IDLE && mode != request)) Error_Handler();
    const bool app_clock = mode >= PM_IDLE;
    const bool internal = app_clock ? (request & PM_INTERNAL) != 0U : (mode != PM_XTAL && mode != PM_XTAL_PLL);
    const bool use_pll = app_clock || mode == PM_HRC_PLL || mode == PM_XTAL_PLL || mode == PM_HALF_PLL;
    LL_PERIPH_WE(LL_PERIPH_ALL);
    SRAM_SetWaitCycle(SRAM_SRAM_ALL, SRAM_WAIT_CYCLE1, SRAM_WAIT_CYCLE1);
#if ACQ_SYSCLK_MHZ == 32
    SRAM_SetWaitCycle(SRAM_SRAM12, SRAM_WAIT_CYCLE0, SRAM_WAIT_CYCLE0);
    if (CM_SRAMC->WTCR & (SRAMC_WTCR_SRAM12_RWT | SRAMC_WTCR_SRAM12_WWT)) Error_Handler();
#endif
    if (EFM_SetWaitCycle(EFM_WAIT_CYCLE3) != LL_OK || CLK_HrcCmd(ENABLE) != LL_OK) Error_Handler();
    if (request & PM_CACHE) EFM_CacheCmd(ENABLE);
    if (!internal || mode == PM_HRC_XTAL) start_xtal();
    if (use_pll) {
        stc_clock_pll_init_t pll = {0};
        (void)CLK_PLLStructInit(&pll);
        pll.u8PLLState = CLK_PLL_ON;
        pll.PLLCFGR_f.PLLSRC = internal ? CLK_PLL_SRC_HRC : CLK_PLL_SRC_XTAL;
        pll.PLLCFGR_f.PLLM = (internal ? HRC_VALUE : XTAL_VALUE) / 4000000U - 1U;
        pll.PLLCFGR_f.PLLN = 63U;
        pll.PLLCFGR_f.PLLP = 256U / ACQ_SYSCLK_MHZ - 1U;
        pll.PLLCFGR_f.PLLQ = ACQ_ADC_FAST ? 4U : 3U;
        pll.PLLCFGR_f.PLLR = pll.PLLCFGR_f.PLLP;
        if (CLK_PLLInit(&pll) != LL_OK) Error_Handler();
    }
    const uint32_t half = CLK_EXCLK_DIV2 | CLK_PCLK0_DIV2 | CLK_PCLK1_DIV2 |
                          CLK_PCLK2_DIV2 | CLK_PCLK3_DIV2 | CLK_PCLK4_DIV2;
    const bool divide = mode == PM_HALF || mode == PM_HALF_PLL;
    if (app_clock || divide) CM_CMU->SCFGR = half;
    else CM_CMU->SCFGR = CLK_EXCLK_DIV2;
    if (divide) CLK_SetClockDiv(CLK_BUS_HCLK, CLK_HCLK_DIV2);
    CLK_SetSysClockSrc(app_clock ? CLK_SYSCLK_SRC_PLL : (internal ? CLK_SYSCLK_SRC_HRC : CLK_SYSCLK_SRC_XTAL));
    if (!internal && CLK_HrcCmd(DISABLE) != LL_OK) Error_Handler();
    if (app_clock && ACQ_ADC_FAST) CLK_SetPeriClockSrc(CLK_PERIPHCLK_PLLQ);
    SystemCoreClockUpdate();
    const uint32_t expected = app_clock ? ACQ_SYSCLK_MHZ * 1000000U : (!internal ? XTAL_VALUE : HRC_VALUE / (divide ? 2U : 1U));
    s_power.hclk = CLK_GetBusClockFreq(CLK_BUS_HCLK);
    s_power.sys = CM_CMU->CKSWR & CMU_CKSWR_CKSW;
    s_power.div = CM_CMU->SCFGR;
    s_power.pll = CM_CMU->PLLCFGR;
    s_power.cache = !!(CM_EFM->FRMC & EFM_FRMC_CACHE);
    s_power.rate = ACQ_ADC_RATE_HZ;
    s_power.periph = CM_CMU->PERICKSEL & CMU_PERICKSEL_PERICKSEL;
    if (s_power.hclk != expected || SysTick_Config(expected / 1000U) != 0U) Error_Handler();
}

/* 只在分项测量时由 SysTick 观察转换是否持续，不进入正式应用。 */
static void power_tick(void)
{
    ++s_power.ticks;
    if (s_power.state != 0x504D0003U) return;
    const uint32_t mode = s_power_mode;
#if ACQ_SYSCLK_MHZ == 32
    if (mode >= PM_PAIR_IDLE) {
        if (mode >= PM_PAIR_DMA && DMA_GetErrStatus(CM_DMA2, DMA_FLAG_TRANS_ERR_CH1 | DMA_FLAG_REQ_ERR_CH1)) ++s_power.errors;
    } else if (mode >= PM_UART_IDLE) {
        component_uart_tick(mode);
        return;
    }
    if (mode < PM_TIMER1 && (mode < PM_PAUSED || mode > PM_BOTH) && mode != PM_NO_PGA) return;
    /* 停用 DMA 时用 EOCA 的逐毫秒再置位代替地址变化，不能把这个计数当成点数。 */
    if (mode == PM_CONVERT1 || mode == PM_BOTH_NO_DMA) {
        if (ADC_GetStatus(CM_ADC1, ADC_FLAG_EOCA)) ++s_power.primary;
        ADC_ClearStatus(CM_ADC1, ADC_FLAG_EOCA);
    }
    if (mode == PM_CONVERT2 || mode == PM_BOTH_NO_DMA) {
        if (ADC_GetStatus(CM_ADC2, ADC_FLAG_EOCA)) ++s_power.aux;
        ADC_ClearStatus(CM_ADC2, ADC_FLAG_EOCA);
    }
#else
    if ((mode < PM_PAUSED || mode > PM_BOTH) && mode != PM_NO_PGA) return;
#endif
    const uint32_t x = CM_DMA1->MONDAR0, y = CM_DMA2->MONDAR0;
    if (s_power.last_primary != x) ++s_power.primary;
    if (s_power.last_aux != y) ++s_power.aux;
    s_power.last_primary = x;
    s_power.last_aux = y;
    if (DMA_GetErrStatus(CM_DMA1, DMA_FLAG_TRANS_ERR_CH0 | DMA_FLAG_REQ_ERR_CH0) ||
        DMA_GetErrStatus(CM_DMA2, DMA_FLAG_TRANS_ERR_CH0 | DMA_FLAG_REQ_ERR_CH0)) ++s_power.errors;
}

static void power_run(void)
{
    const uint32_t mode = s_power_mode;
    if (mode == PM_DMA || mode == PM_GATES)
        FCG_Fcg0PeriphClockCmd(FCG0_PERIPH_DMA1 | FCG0_PERIPH_DMA2 | FCG0_PERIPH_AOS, ENABLE);
    if (mode == PM_TIMERS || mode == PM_GATES)
        FCG_Fcg2PeriphClockCmd(FCG2_PERIPH_TMR6_1 | FCG2_PERIPH_TMR6_2 | FCG2_PERIPH_TMR6_3, ENABLE);
    if (mode == PM_ADC || mode == PM_GATES)
        FCG_Fcg3PeriphClockCmd(FCG3_PERIPH_ADC1 | FCG3_PERIPH_ADC2, ENABLE);
    if (mode == PM_UART_GATE || mode == PM_GATES)
        FCG_Fcg1PeriphClockCmd(FCG1_PERIPH_USART1 | FCG1_PERIPH_USART3, ENABLE);
    bool sample = (mode >= PM_PAUSED && mode <= PM_BOTH) || mode == PM_NO_PGA;
#if ACQ_SYSCLK_MHZ == 32
    if (mode >= PM_PAIR_IDLE) sample = true;
    else if (mode >= PM_UART_IDLE) component_uart(mode);
    else if (mode >= PM_TIMER1) sample = true;
    else if (mode >= PM_DMA1_GATE) component_gate(mode);
#endif
    if (sample) {
        sampling_state_t state = {0};
        settings_init();
        sampling_init();
        do {
            sampling_service();
            sampling_get_state(&state);
            if (HAL_GetTick() > 3000U) Error_Handler();
        } while (!state.frames);
        TMR6_HWStartCmd(CM_TMR6_1, DISABLE);
        TMR6_HWStartCmd(CM_TMR6_3, DISABLE);
#if ACQ_SYSCLK_MHZ == 32
        if (mode >= PM_PAIR_IDLE) component_uart(mode);
        else if (mode >= PM_TIMER1) component_adc(mode);
#endif
        if (mode == PM_PAUSED || mode == PM_NO_PGA || mode == PM_AUX) TMR6_Stop(CM_TMR6_1);
        if (mode == PM_PAUSED || mode == PM_NO_PGA || mode == PM_PRIMARY) TMR6_Stop(CM_TMR6_3);
    }
    if (mode == PM_NO_PGA) ADC_PGA_Cmd(CM_ADC1, ADC_PGA1, DISABLE);
    if (mode == PM_NO_TICK) SysTick->CTRL = 0U;
    s_power.stable = CM_CMU->OSCSTBSR;
    s_power.state = 0x504D0003U;
    if (mode == PM_APP || mode == PM_APP_SLEEP) return;
    if (mode == PM_BUSY) for (;;) __NOP();
    for (;;) __WFI();
}
#endif
