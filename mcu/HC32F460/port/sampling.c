/** @file sampling.c @brief HC32 定时采样、PPS/故障锁存和录波环。 */
#include "main.h"
#include "sampling.h"
#include "aux_trigger.h"
#include "fault_gate.h"
#include "device/os.h"
#include "hc32_ll.h"
#include "dma_channels.h"

enum {
    RING_FRAMES = 61440U,
    DMA_FRAMES = ACQ_ADC_FAST ? RING_FRAMES : 1024U,
    ARM_GUARD    = SAMPLING_TICK_HZ / 10000U, /**< 比较点至少提前 100 us，避免配置时错过比较。 */
    TICKS_PER_US = 16U,
    FIRST_DELAY  = SAMPLING_TICK_HZ / 100U,
    LOCAL_WAIT   = SAMPLING_TICK_HZ * 6U / 5U
};

static volatile sampling_state_t s_state; /**< 捕获 ISR 与任务共享的时标及采样纪元。 */
static volatile uint64_t s_overflow;      /**< TMR6_2 已处理的 16 位溢出高位。 */
#if ACQ_ADC_FAST
/* 压测只改变重装频率，不改变样本地址、触发速率或环容量。 */
#if defined(ACQ_DMA_STRESS)
#if !ACQ_IDLE_WFI || ACQ_SYSCLK_MHZ != 32
#error "DMA stress is only for 32 MHz idle bench"
#endif
enum { DMA_SEGMENTS = 48U };
#else
enum { DMA_SEGMENTS = 1U };
#endif
_Static_assert(RING_FRAMES % DMA_SEGMENTS == 0, "whole DMA segments");
static stc_dma_llp_descriptor_t s_reload[DMA_SEGMENTS] __attribute__((section(".bss.acq_dma"), aligned(32)));
static volatile uint16_t s_ring[RING_FRAMES] __attribute__((aligned(4)));
_Static_assert(RING_FRAMES <= 65535U, "DMA count exceeds 16 bits");
#else
static volatile uint16_t s_dma[DMA_FRAMES] __attribute__((section(".bss.acq_dma"), aligned(4))); /**< ADC DMA 循环目标，按半字写入。 */
static uint16_t s_ring[RING_FRAMES];                                                             /**< 软件录波环，按 256 点块提交。 */
#endif
static uint64_t s_armed_at;      /**< TMR6_1 硬件启动比较点。 */
static uint64_t s_wait_since;    /**< 等待 PPS 的本地起始点。 */
static uint64_t s_last_progress; /**< 最后一次 ADC DMA 写入推进的观察时刻。 */
static uint64_t s_last_poll;     /**< DMA 游标上次核对时刻。 */
static uint32_t s_seen_pps;      /**< 最近一次用来布置启动点的 PPS 序号。 */
static uint32_t s_write;         /**< 上次检查的 DMA 写入游标。 */
static uint32_t s_pending;       /**< 当前未写入录波环的完整样本数。 */
static bool s_active;            /**< DMA 与采样定时器已挂接。 */

/**
 * @brief 读同一时基的扩展 tick，纳入尚未分发的计数溢出。
 * @return 同一临界区内扩展的 64 位 Timer6 计数，单位为 tick。
 */
static uint64_t ticks_locked(void)
{
    uint32_t before = CM_TMR6_2->CNTER;
    bool overflow   = (CM_TMR6_2->STFLR & TMR6_FLAG_OVF) != 0U;
    uint32_t now    = CM_TMR6_2->CNTER;
    return s_overflow + ((overflow || now < before) ? 65536U : 0U) + now;
}

/** @brief 延长硬件计数器高位，计数范围每 65536 tick 进入本回调。 */
static void wrap_irq(void)
{
    TMR6_ClearStatus(CM_TMR6_2, TMR6_FLAG_OVF);
    s_overflow += 65536U;
}

/**
 * @brief 将捕获的 16 位值匹配最近一圈，正确处理在回绕前锁存的边沿。
 * @param[in] low 本次中断锁存的 16 位计数，须在下一圈之前读取。
 * @return 与当前扩展时基对应的捕获 tick。
 */
static uint64_t capture_tick(uint32_t low)
{
    uint64_t now = ticks_locked();
    return now - (uint16_t)((uint16_t)now - (uint16_t)low);
}

/** @brief 发布 PA9 PPS 的硬件锁存时刻。 */
static void pps_irq(void)
{
    uint32_t key   = os_lock();
    uint32_t value = TMR6_GetCompareValue(CM_TMR6_2, TMR6_CMP_REG_A);
    TMR6_ClearStatus(CM_TMR6_2, TMR6_FLAG_MATCH_A);
    const uint64_t tick = capture_tick(value);
    if (s_state.pps_count != 0U) {
        const uint64_t period = tick - s_state.pps_tick;
        if (tick <= s_state.pps_tick || period < SAMPLING_TICK_HZ / 2U) {
            ++s_state.pps_rejected;
            os_unlock(key);
            return;
        }
        s_state.pps_period_ticks = period;
    }
    s_state.pps_tick = tick;
    ++s_state.pps_count;
    os_unlock(key);
}

static volatile fault_gate_t s_gate;

/** 在同一临界区内判定、计数并发布时间戳。 */
static uint32_t publish_fault(uint64_t tick)
{
    const uint64_t dead = (uint64_t)setting(CFG_DEAD) * SAMPLING_TICK_HZ;
    const uint64_t hold = dead < SAMPLING_TICK_HZ / 4U ? SAMPLING_TICK_HZ / 4U : dead;
    if (!fault_gate_take(&s_gate, tick, hold)) return 0U;
    s_state.fault_tick = tick;
    return ++s_state.fault_count;
}

void sampling_release_record(uint32_t id, uint64_t tick)
{
    const uint32_t key = os_lock();
    if (s_state.fault_count == id && s_state.fault_tick == tick) s_gate.unread = false;
    os_unlock(key);
}

/** @brief 发布 PB0 故障输入的硬件锁存时刻，任务据此寻找录波帧。 */
static void fault_irq(void)
{
    uint32_t key   = os_lock();
    uint32_t value = TMR6_GetCompareValue(CM_TMR6_2, TMR6_CMP_REG_B);
    TMR6_ClearStatus(CM_TMR6_2, TMR6_FLAG_MATCH_B);
    (void)publish_fault(capture_tick(value));
    os_unlock(key);
}

/**
 * @brief 将定时器事件映射到可编程 NVIC 向量，同优先级事件不嵌套。
 * @param[in] irq 空闲的 NVIC 中断向量号。
 * @param[in] source 该向量绑定的定时器事件源。
 * @param[in] callback 非空 ISR，绑定后须在采样期间持续有效。
 */
static void bind_irq(IRQn_Type irq, en_int_src_t source, void (*callback)(void))
{
    stc_irq_signin_config_t cfg = {.enIntSrc = source, .enIRQn = irq, .pfnCallback = callback};
    if (INTC_IrqSignIn(&cfg) != LL_OK) {
        Error_Handler();
    }
    NVIC_ClearPendingIRQ(irq);
    NVIC_SetPriority(irq, 1U);
    NVIC_EnableIRQ(irq);
}

static volatile uint16_t s_aux[AUX_RING][AUX_CHANNELS] __attribute__((section(".bss.adc2"), aligned(4)));
static stc_dma_llp_descriptor_t s_aux_reload __attribute__((section(".bss.adc2"), aligned(32)));
static uint16_t s_aux_saved[AUX_FRAMES * AUX_CHANNELS];
static uint64_t s_aux_tick;
static uint64_t s_aux_start;
static uint32_t s_aux_seen;
static bool s_aux_valid;
static bool s_fast_saved;
static uint16_t s_slow_phase;
static slow_wave_t s_slow;
static uint64_t s_aux_polled;

/** @brief DMA2 每次扫描搬运 DR0 至 DR3，源地址每四个半字回卷，目标按整环回卷。 @return DMA 已经就绪时为真。 */
static bool arm_aux(void)
{
    const stc_dma_init_t cfg = {
        .u32SrcAddr = (uint32_t)&CM_ADC2->DR0, .u32DestAddr = (uint32_t)s_aux, .u32TransCount = AUX_RING, .u32BlockSize = AUX_CHANNELS, .u32DataWidth = DMA_DATAWIDTH_16BIT, .u32SrcAddrInc = DMA_SRC_ADDR_INC, .u32DestAddrInc = DMA_DEST_ADDR_INC};
    const stc_dma_repeat_init_t rpt = {.u32Mode = DMA_RPT_SRC, .u32SrcCount = AUX_CHANNELS};
    const stc_dma_llp_init_t llp    = {.u32State = DMA_LLP_ENABLE, .u32Mode = DMA_LLP_WAIT, .u32Addr = (uint32_t)&s_aux_reload};
    s_aux_reload                    = (stc_dma_llp_descriptor_t){
        .SARx = cfg.u32SrcAddr, .DARx = cfg.u32DestAddr, .DTCTLx = (AUX_RING << DMA_DTCTL_CNT_POS) | AUX_CHANNELS, .RPTx = AUX_CHANNELS, .LLPx = llp.u32Addr, .CHCTLx = DMA_DATAWIDTH_16BIT | DMA_SRC_ADDR_INC | DMA_DEST_ADDR_INC | DMA_RPT_SRC | DMA_LLP_ENABLE};
    __DMB();
    return DMA_Init(CM_DMA2, DMA_CH0, &cfg) == LL_OK && DMA_RepeatInit(CM_DMA2, DMA_CH0, &rpt) == LL_OK &&
           DMA_LlpInit(CM_DMA2, DMA_CH0, &llp) == LL_OK && dma2_channel(DMA_CH0, ENABLE) == LL_OK;
}

/** @brief 可选软件触发。使用原速样本时标，PB0 在临界区前到达时保留硬件事件。
 * @param[in] first 首个待处理帧。 @param[in] end 已完成帧的后一位置。 */
static void check_aux_trigger(uint64_t first, uint64_t end)
{
    static bool above;
    const uint32_t mask = setting(CFG_TRIGGER);
    if (!mask || first < (AUX_PRE + SLOW_FIRST) * SLOW_DIV || end <= first || end - first > 128U) {
        above = false;
        return;
    }
    for (uint64_t i = first; i < end; ++i) {
        const uint64_t tick = s_aux_start + (i + 1U) * AUX_TICKS;
        const bool trip = ((mask & 1U) && aux_trip(s_aux, (uint32_t)i, 2U, setting(CFG_VOLT_STEP), setting(CFG_VOLT_PP))) ||
                          ((mask & 2U) && aux_trip(s_aux, (uint32_t)i, 1U, setting(CFG_CURR_STEP), setting(CFG_CURR_PP)));
        const bool rising = trip && !above;
        above = trip;
        if (!rising) continue;
        const uint32_t key = os_lock();
        /* PB0 抢先时或同批次再次越限时仍需统计被抑制的边沿。 */
        (void)publish_fault(tick);
        os_unlock(key);
    }
}

/** @brief 以故障硬件时间定位 ADC2 帧。主循环等后窗齐全，再核对 DMA 游标，拒绝跨圈和跨纪元数据。
 */
static void capture_aux(void)
{
    /* 同一临界区先取计数与 DMA 游标，避免 64 位除法和抢占导致两份快照错开。 */
    const uint32_t key = os_lock();
    const uint64_t now = ticks_locked();
    const uint32_t dest = CM_DMA2->MONDAR0;
    os_unlock(key);
    if (now <= s_aux_start) return;
    const uint64_t elapsed = now - s_aux_start;
    const uint64_t expected = elapsed / AUX_TICKS;
    const uint32_t cursor = (dest - (uint32_t)s_aux) / sizeof(s_aux[0]);
    const uint32_t lag = (uint32_t)(expected + 1U - cursor) & (AUX_RING - 1U);
    if (expected != s_aux_polled && expected > 1U && cursor <= AUX_RING && lag <= 2U) {
        if (s_aux_polled) check_aux_trigger(s_aux_polled - 1U, expected - 1U);
        s_aux_polled = expected;
        slow_push(&s_slow, s_aux, expected - 1U);
    }
    if (s_aux_seen == s_state.fault_count) return;
    sampling_state_t state = {0};
    sampling_get_state(&state);
    if (s_aux_tick != state.fault_tick) {
        s_aux_tick = state.fault_tick;
        s_fast_saved = false;
        s_aux_valid = false;
        s_slow_phase = 0U;
    }
    if (state.fault_tick <= s_aux_start || now < state.fault_tick) return;
    if (!s_fast_saved) {
        uint64_t index = 0U;
        const aux_result_t result = aux_window(s_aux_start, state.fault_tick, now, cursor, &index);
        if (result == AUX_WAIT) return;
        if (result == AUX_GAP) {
            s_aux_seen = state.fault_count;
            return;
        }
        for (uint32_t i = 0U; i < AUX_FRAMES; ++i) {
            const uint32_t row = ((uint32_t)index + i) & (AUX_RING - 1U);
            for (uint32_t ch = 0U; ch < AUX_CHANNELS; ++ch) s_aux_saved[i * AUX_CHANNELS + ch] = s_aux[row][ch];
        }
        if (sampling_now_us() * TICKS_PER_US >= s_aux_start + (index + AUX_RING) * AUX_TICKS ||
            DMA_GetErrStatus(CM_DMA2, DMA_FLAG_TRANS_ERR_CH0 | DMA_FLAG_REQ_ERR_CH0) != RESET) {
            s_aux_seen = state.fault_count;
            return;
        }
        s_fast_saved = true;
    }
    const uint64_t offset = state.fault_tick - s_aux_start;
    const aux_result_t slow = slow_copy(&s_slow, offset, s_aux_saved);
    if (slow == AUX_WAIT && now - state.fault_tick < 248000U * TICKS_PER_US) return;
    if (slow == AUX_READY) s_slow_phase = (uint16_t)(SLOW_TICKS - (offset - 1U) % SLOW_TICKS);
    s_aux_valid = true;
    s_aux_seen = state.fault_count;
}

uint16_t sampling_slow_phase(uint64_t tick)
{
    return sampling_aux_record(tick) ? s_slow_phase : 0U;
}

/** @brief 读取主环最新发布点和 DMA2 最近完成的整帧，不改变录波状态。
 * @param[out] values 至少五个半字。 @return DMA 游标与采样时间一致且复制有效。 */
bool sampling_preview(uint16_t values[5])
{
    if (!s_active || !values || !s_state.frames || !sampling_read(s_state.epoch, s_state.frames - 1U, values)) return false;
    const uint32_t key = os_lock();
    const uint64_t now = ticks_locked();
    const uint32_t dest = CM_DMA2->MONDAR0;
    os_unlock(key);
    if (now < s_aux_start + 2U * AUX_TICKS) return false;
    const uint32_t cursor = (dest - (uint32_t)s_aux) / sizeof(s_aux[0]);
    if (cursor > AUX_RING) return false;
    const uint32_t row = (cursor - 1U) & (AUX_RING - 1U);
    for (uint32_t i = 0U; i < AUX_CHANNELS; ++i) values[i + 1U] = s_aux[row][i];
    /* 只对取样过程计时，64 位除法及一致性检查在本地副本上进行。 */
    const uint32_t end_key = os_lock();
    const uint64_t end = ticks_locked();
    os_unlock(end_key);
    const uint32_t expected = (uint32_t)((now - s_aux_start) / AUX_TICKS);
    return end - now < AUX_TICKS && ((expected + 1U - cursor) & (AUX_RING - 1U)) <= 2U &&
           DMA_GetErrStatus(CM_DMA2, DMA_FLAG_TRANS_ERR_CH0 | DMA_FLAG_REQ_ERR_CH0) == RESET;
}

/** @brief 按捕获时间匹配四路快照。 @param[in] tick 故障硬件时刻。 @return 主循环借用的交织样本或空指针。 */
const uint16_t *sampling_aux_record(uint64_t tick)
{
    return s_aux_valid && s_aux_tick == tick ? s_aux_saved : NULL;
}

/* 只屏蔽错误中断，保留硬件错误标志给主循环原有的停采与缺口处理。 */
static void adc_dma_error_irq(void)
{
    const uint32_t dest = CM_DMA1->MONDAR0;
    s_state.dma_left = CM_DMA1->MONDTCTL0 >> DMA_DTCTL_CNT_POS;
    s_state.dma_flags = CM_DMA1->INTSTAT0;
#if ACQ_ADC_FAST
    s_state.dma_position = (dest - (uint32_t)s_ring) / sizeof(s_ring[0]);
#else
    s_state.dma_position = (dest - (uint32_t)s_dma) / sizeof(s_dma[0]);
#endif
    DMA_ErrIntCmd(CM_DMA1, DMA_INT_TRANS_ERR_CH0 | DMA_INT_REQ_ERR_CH0, DISABLE);
}

/** @brief 配置 TMR6 硬件触发、ADC1 单次转换、DMA 请求和两路硬件捕获。 */
void sampling_init(void)
{
    FCG_Fcg0PeriphClockCmd(FCG0_PERIPH_DMA1 | FCG0_PERIPH_DMA2 | FCG0_PERIPH_AOS, ENABLE);
    FCG_Fcg2PeriphClockCmd(FCG2_PERIPH_TMR6_1 | FCG2_PERIPH_TMR6_2 | FCG2_PERIPH_TMR6_3, ENABLE);
    FCG_Fcg3PeriphClockCmd(FCG3_PERIPH_ADC1 | FCG3_PERIPH_ADC2, ENABLE);
    DMA_Cmd(CM_DMA1, ENABLE);
    bind_irq(INT006_IRQn, INT_SRC_DMA1_ERR, adc_dma_error_irq);
    DMA_Cmd(CM_DMA2, ENABLE);
    GPIO_AnalogCmd(GPIO_PORT_A, GPIO_PIN_04 | GPIO_PIN_05 | GPIO_PIN_06 | GPIO_PIN_07, ENABLE);
    GPIO_AnalogCmd(GPIO_PORT_A, GPIO_PIN_01, ENABLE);
    GPIO_SetFunc(GPIO_PORT_A, GPIO_PIN_09, GPIO_FUNC_3);
    GPIO_SetFunc(GPIO_PORT_B, GPIO_PIN_00, GPIO_FUNC_3);
#if ACQ_SYSCLK_MHZ == 64
    const uint32_t timer_div = TMR6_CLK_DIV2;
#else
    const uint32_t timer_div = TMR6_CLK_DIV1;
#endif
    const stc_tmr6_init_t timer = {
        .u8CountSrc     = TMR6_CNT_SRC_SW,
        .sw_count       = {.u32ClockDiv = timer_div, .u32CountMode = TMR6_MD_SAWTOOTH, .u32CountDir = TMR6_CNT_UP},
        .u32PeriodValue = 65535U};
    stc_tmr6_init_t sample_timer = timer;
    sample_timer.u32PeriodValue  = SAMPLING_TICKS_PER_FRAME - 1U;
    const stc_adc_init_t adc     = {.u16ScanMode   = ADC_MD_SEQA_SINGLESHOT,
                                    .u16Resolution = ADC_RESOLUTION_12BIT,
                                    .u16DataAlign  = ADC_DATAALIGN_RIGHT};
    if (TMR6_Init(CM_TMR6_1, &sample_timer) != LL_OK ||
        TMR6_Init(CM_TMR6_2, &timer) != LL_OK || ADC_Init(CM_ADC1, &adc) != LL_OK) {
        Error_Handler();
    }
    sample_timer.u32PeriodValue = AUX_TICKS - 1U;
    if (TMR6_Init(CM_TMR6_3, &sample_timer) != LL_OK || ADC_Init(CM_ADC2, &adc) != LL_OK) Error_Handler();
    for (uint8_t ch = ADC_CH0; ch <= ADC_CH3; ++ch) {
        ADC_ChCmd(CM_ADC2, ADC_SEQ_A, ch, ENABLE);
        ADC_SetSampleTime(CM_ADC2, ch, 56U);
    }
    ADC_DataRegAutoClearCmd(CM_ADC2, ENABLE);
    AOS_SetTriggerEventSrc(AOS_ADC2_0, EVT_SRC_TMR6_3_OVF);
    ADC_TriggerConfig(CM_ADC2, ADC_SEQ_A, ADC_HARDTRIG_EVT0);
    AOS_SetTriggerEventSrc(AOS_DMA2_0, EVT_SRC_ADC2_EOCA);
    TMR6_HWStartCondCmd(CM_TMR6_3, TMR6_START_COND_EVT0, ENABLE);
    TMR6_SetFunc(CM_TMR6_2, TMR6_CH_A, TMR6_PIN_CAPT_INPUT);
    TMR6_SetFunc(CM_TMR6_2, TMR6_CH_B, TMR6_PIN_CAPT_INPUT);
    TMR6_SetFilterClockDiv(CM_TMR6_2, TMR6_IO_PWMA, TMR6_FILTER_CLK_DIV64);
    TMR6_FilterCmd(CM_TMR6_2, TMR6_IO_PWMA, ENABLE);
    TMR6_HWCaptureCondCmd(CM_TMR6_2, TMR6_CH_A, TMR6_CAPT_COND_PWMA_RISING, ENABLE);
    TMR6_HWCaptureCondCmd(CM_TMR6_2, TMR6_CH_B, TMR6_CAPT_COND_PWMB_RISING, ENABLE);
    bind_irq(INT000_IRQn, INT_SRC_TMR6_2_OVF, wrap_irq);
    bind_irq(INT001_IRQn, INT_SRC_TMR6_2_GCMP_A, pps_irq);
    bind_irq(INT002_IRQn, INT_SRC_TMR6_2_GCMP_B, fault_irq);
    TMR6_ClearStatus(CM_TMR6_2, TMR6_FLAG_OVF | TMR6_FLAG_MATCH_A | TMR6_FLAG_MATCH_B);
    TMR6_IntCmd(CM_TMR6_2, TMR6_INT_OVF | TMR6_INT_MATCH_A | TMR6_INT_MATCH_B, ENABLE);
    TMR6_Start(CM_TMR6_2);
#if ACQ_ADC_PGA_ENABLE
    _Static_assert((unsigned)ACQ_ADC_PGA_GAIN <= ADC_PGA_GAIN_32, "invalid PGA gain code");
    ADC_PGA_SelectInputSrc(CM_ADC1, ADC_PGA_PIN_ADC1_PA1);
    ADC_PGA_Config(CM_ADC1, ADC_PGA1, ACQ_ADC_PGA_GAIN, ADC_PGA_VSS_AVSS);
    ADC_PGA_Cmd(CM_ADC1, ADC_PGA1, ENABLE);
#endif
    ADC_ChCmd(CM_ADC1, ADC_SEQ_A, ADC_CH1, ENABLE);
    ADC_SetSampleTime(CM_ADC1, ADC_CH1, ACQ_ADC_SAMPLE_CYCLES);
    ADC_DataRegAutoClearCmd(CM_ADC1, ENABLE);
    AOS_SetTriggerEventSrc(AOS_ADC1_0, EVT_SRC_TMR6_1_OVF);
    ADC_TriggerConfig(CM_ADC1, ADC_SEQ_A, ADC_HARDTRIG_EVT0);
    AOS_SetTriggerEventSrc(AOS_DMA1_0, EVT_SRC_ADC1_EOCA);
    AOS_SetTriggerEventSrc(AOS_TMR6_0, EVT_SRC_TMR6_2_GCMP_C);
    TMR6_HWStartCondCmd(CM_TMR6_1, TMR6_START_COND_EVT0, ENABLE);
}

/**
 * @brief 停止触发，记录旧纪元失效原因及 DMA 服务间隔，再重新等待 PPS。
 * @param[in] now 主循环最近一次观察到的 Timer6 扩展 tick。
 * @param[in] reason 本次停止的原因，随状态快照发布。
 */
static void stop_acquisition(uint64_t now, sampling_restart_t reason)
{
    TMR6_HWStartCmd(CM_TMR6_1, DISABLE);
    TMR6_HWStartCmd(CM_TMR6_3, DISABLE);
    TMR6_Stop(CM_TMR6_1);
    TMR6_Stop(CM_TMR6_3);
    ADC_TriggerCmd(CM_ADC2, ADC_SEQ_A, DISABLE);
    (void)ADC_Stop(CM_ADC2);
    (void)dma2_channel(DMA_CH0, DISABLE);
    DMA_ClearErrStatus(CM_DMA2, DMA_FLAG_TRANS_ERR_CH0 | DMA_FLAG_REQ_ERR_CH0);
    ADC_TriggerCmd(CM_ADC1, ADC_SEQ_A, DISABLE);
    (void)ADC_Stop(CM_ADC1);
    (void)DMA_ChCmd(CM_DMA1, DMA_CH0, DISABLE);
    DMA_ClearErrStatus(CM_DMA1, DMA_FLAG_TRANS_ERR_CH0 | DMA_FLAG_REQ_ERR_CH0);
    s_active               = false;
    s_armed_at             = 0U;
    s_wait_since           = now;
    s_state.frames         = 0U;
    s_state.restart_reason = reason;
    const uint64_t gap_us  = reason == SAMPLING_RESTART_ARM ? 0U : (now - s_last_poll) / TICKS_PER_US;
    s_state.restart_gap_us = gap_us > UINT32_MAX ? UINT32_MAX : (uint32_t)gap_us;
    ++s_state.restarts;
}

/**
 * @brief 先布置循环 DMA，再由捕获时基上的比较点启动采样定时器。
 * @param[in] start 同一时基下一次硬件启动的绝对 tick。
 * @return 比较触发和 DMA 就绪时为真，失败后由主循环执行停止流程。
 */
static bool arm_acquisition(uint64_t start)
{
    if (!arm_aux()) return false;
    NVIC_ClearPendingIRQ(INT006_IRQn);
    DMA_ErrIntCmd(CM_DMA1, DMA_INT_TRANS_ERR_CH0 | DMA_INT_REQ_ERR_CH0, ENABLE);
    const stc_dma_init_t cfg = {
        .u32SrcAddr = (uint32_t)&CM_ADC1->DR1,
#if ACQ_ADC_FAST
        .u32DestAddr   = (uint32_t)s_ring,
        .u32TransCount = RING_FRAMES / DMA_SEGMENTS,
#else
        .u32DestAddr = (uint32_t)s_dma,
#endif
        .u32DataWidth   = DMA_DATAWIDTH_16BIT,
        .u32BlockSize   = 1U,
        .u32DestAddrInc = DMA_DEST_ADDR_INC};
#if ACQ_ADC_FAST
    const stc_dma_llp_init_t llp = {
        .u32State = DMA_LLP_ENABLE, .u32Mode = DMA_LLP_WAIT, .u32Addr = (uint32_t)&s_reload[1U % DMA_SEGMENTS]};
    for (uint32_t i = 0U; i < DMA_SEGMENTS; ++i) {
        s_reload[i] = (stc_dma_llp_descriptor_t){
            .SARx = cfg.u32SrcAddr, .DARx = (uint32_t)&s_ring[i * cfg.u32TransCount],
            .DTCTLx = (cfg.u32TransCount << DMA_DTCTL_CNT_POS) | cfg.u32BlockSize,
            .LLPx = (uint32_t)&s_reload[(i + 1U) % DMA_SEGMENTS],
            .CHCTLx = cfg.u32DataWidth | cfg.u32DestAddrInc | DMA_LLP_ENABLE};
    }
    __DMB();
    if (DMA_Init(CM_DMA1, DMA_CH0, &cfg) != LL_OK ||
        DMA_LlpInit(CM_DMA1, DMA_CH0, &llp) != LL_OK ||
#else
    const stc_dma_repeat_init_t repeat = {.u32Mode = DMA_RPT_DEST, .u32DestCount = DMA_FRAMES};
    if (DMA_Init(CM_DMA1, DMA_CH0, &cfg) != LL_OK ||
        DMA_RepeatInit(CM_DMA1, DMA_CH0, &repeat) != LL_OK ||
#endif
        DMA_ChCmd(CM_DMA1, DMA_CH0, ENABLE) != LL_OK) {
        return false;
    }
    uint32_t key = os_lock();
    uint64_t now = ticks_locked();
    bool safe    = start > now + ARM_GUARD && start - now < 65536U;
    if (safe) {
        s_aux_start = start;
        s_aux_polled = 0U;
        s_slow.first = 0U;
        s_slow.next = 0U;
        s_aux_seen = s_state.fault_count;
        TMR6_SetCountValue(CM_TMR6_3, 0U);
        TMR6_HWStartCmd(CM_TMR6_3, ENABLE);
        ADC_TriggerCmd(CM_ADC2, ADC_SEQ_A, ENABLE);
        TMR6_SetCountValue(CM_TMR6_1, 0U);
        TMR6_SetCompareValue(CM_TMR6_2, TMR6_CMP_REG_C, (uint16_t)start);
        TMR6_HWStartCmd(CM_TMR6_1, ENABLE);
        ADC_TriggerCmd(CM_ADC1, ADC_SEQ_A, ENABLE);
        s_state.first_tick = start + SAMPLING_TICKS_PER_FRAME;
        ++s_state.epoch;
        s_write         = 0U;
        s_pending       = 0U;
        s_last_poll     = start;
        s_last_progress = start;
        s_active        = true;
    }
    os_unlock(key);
    return safe;
}

static bool s_maintenance;

#if ACQ_BENCH_BOOST
static uint32_t s_switches;

uint32_t sampling_switch_count(void)
{
    return s_switches;
}

/** @brief 主循环独占。先停两个触发源，保留 DMA 写游标供原纪元最后一轮复制校验。 */
bool sampling_switch_begin(bool high, uint32_t consumed)
{
    if (!s_active || !s_state.frames || s_maintenance || !board_clock_idle() ||
        DMA_GetErrStatus(CM_DMA1, DMA_FLAG_TRANS_ERR_CH0 | DMA_FLAG_REQ_ERR_CH0) != RESET ||
        DMA_GetErrStatus(CM_DMA2, DMA_FLAG_TRANS_ERR_CH0 | DMA_FLAG_REQ_ERR_CH0) != RESET) return false;
    const uint32_t key = os_lock();
    if (consumed != s_state.fault_count || s_aux_seen != consumed ||
        (CM_TMR6_2->STFLR & TMR6_FLAG_MATCH_B) != 0U) {
        os_unlock(key);
        return false;
    }
    TMR6_Stop(CM_TMR6_1);
    TMR6_Stop(CM_TMR6_3);
    board_clock_switch(high);
    ++s_switches;
    os_unlock(key);
    return true;
}

/** @brief 跨时钟间隙禁止拼接。重装 DMA，从新的硬件比较点建立下一纪元。 */
void sampling_switch_end(void)
{
    stop_acquisition(sampling_now_us() * TICKS_PER_US, SAMPLING_RESTART_CLOCK);
    const uint64_t now = sampling_now_us() * TICKS_PER_US;
    s_seen_pps = s_state.pps_count;
    if (!arm_acquisition(now + SAMPLING_TICK_HZ / 400U))
        stop_acquisition(now, SAMPLING_RESTART_ARM);
}
#endif

#if CONFIG_DEBUG_SHELL || defined(ACQ_UART_TX_COMPARE)
/** @brief 主循环调用，与 PB0 中断互斥，不覆盖未消费的硬件事件。 */
uint32_t sampling_test_trigger(uint32_t consumed, bool busy)
{
    const uint32_t key = os_lock();
    const uint64_t tick = ticks_locked();
    uint32_t id = 0U;
    if (s_gate.unread || tick < s_gate.ready_tick) {
        if (s_gate.suppressed != UINT32_MAX) ++s_gate.suppressed;
    } else if (!busy && s_active && !s_maintenance && s_state.fault_count == consumed && consumed != UINT32_MAX &&
               tick >= s_state.first_tick + SAMPLING_TICK_HZ / 4U) {
        id = publish_fault(tick);
    }
    os_unlock(key);
    return id;
}
#endif

/** @brief 主循环切换升级状态，禁止跨擦写间隔拼接录波。 @param[in] active 暂停标志。 */
void sampling_maintenance(bool active)
{
    if (s_maintenance == active) return;
    s_maintenance      = active;
    const uint64_t now = sampling_now_us() * TICKS_PER_US;
    if (active)
        stop_acquisition(now, SAMPLING_RESTART_POLL_GAP);
    else
        s_wait_since = now;
}

/** @brief 校验 DMA 游标并按顺序提交已就绪的 256 点块。 */
void sampling_service(void)
{
    if (s_maintenance) return;
    wired_pps_capture_t capture = {0};
    sampling_get_pps_capture(&capture);
    uint64_t now = capture.now_tick;
    if (!s_active) {
        if (capture.count != s_seen_pps) {
            s_seen_pps = capture.count;
            s_armed_at = capture.capture_tick + FIRST_DELAY;
        } else if (s_armed_at == 0U && now - s_wait_since >= LOCAL_WAIT) {
            s_armed_at = now + FIRST_DELAY;
        }
        if (s_armed_at != 0U && s_armed_at <= now + ARM_GUARD) {
            s_armed_at = now + FIRST_DELAY;
        }
        if (s_armed_at > now && s_armed_at - now < 65536U && !arm_acquisition(s_armed_at)) {
            stop_acquisition(now, SAMPLING_RESTART_ARM);
        }
        return;
    }
    if (DMA_GetErrStatus(CM_DMA2, DMA_FLAG_TRANS_ERR_CH0 | DMA_FLAG_REQ_ERR_CH0) != RESET) {
        s_state.dma_error = 2U;
        stop_acquisition(now, SAMPLING_RESTART_DMA);
        return;
    }
    if (now < s_state.first_tick + SAMPLING_TICKS_PER_FRAME) {
        return;
    }
    TMR6_HWStartCmd(CM_TMR6_1, DISABLE);
    TMR6_HWStartCmd(CM_TMR6_3, DISABLE);
    capture_aux();
#if ACQ_ADC_FAST
    uint32_t pos = (CM_DMA1->MONDAR0 - (uint32_t)s_ring) / sizeof(s_ring[0]);
    if (pos > RING_FRAMES) {
        s_state.dma_error = 3U;
        stop_acquisition(now, SAMPLING_RESTART_DMA);
        return;
    }
    if (pos == RING_FRAMES) {
        pos = 0U;
    }
#else
    uint32_t pos = ((CM_DMA1->MONDAR0 - (uint32_t)s_dma) / sizeof(s_dma[0])) & (DMA_FRAMES - 1U);
#endif
    if (pos != s_write) {
        s_last_progress = now;
    }
    s_pending += pos >= s_write ? pos - s_write : DMA_FRAMES - s_write + pos;
    s_write                   = pos;
    sampling_restart_t reason = SAMPLING_RESTART_NONE;
    if (DMA_GetErrStatus(CM_DMA1, DMA_FLAG_TRANS_ERR_CH0 | DMA_FLAG_REQ_ERR_CH0) != RESET) {
        s_state.dma_error = 1U;
        reason = SAMPLING_RESTART_DMA;
    } else if (now - s_last_poll >= SAMPLING_TICKS_PER_FRAME * DMA_FRAMES) {
        reason = SAMPLING_RESTART_POLL_GAP;
    } else if (now - s_last_progress >= 32000U) {
        reason = SAMPLING_RESTART_STALL;
    } else if (s_pending >= DMA_FRAMES) {
        reason = SAMPLING_RESTART_BACKLOG;
    }
    if (reason != SAMPLING_RESTART_NONE) {
        stop_acquisition(now, reason);
        return;
    }
    s_last_poll = now;
    /* 只处理本次游标快照覆盖的样本。DMA 后续写入的数据留到下次服务。 */
    while (s_pending >= SAMPLING_HALF_FRAMES) {
        if (s_state.frames > UINT64_MAX - SAMPLING_HALF_FRAMES) {
            stop_acquisition(now, SAMPLING_RESTART_COUNTER);
            return;
        }
#if !ACQ_ADC_FAST
        uint32_t read        = (pos - s_pending) & (DMA_FRAMES - 1U);
        uint32_t destination = s_state.frames % RING_FRAMES;
        for (uint32_t i = 0U; i < SAMPLING_HALF_FRAMES; ++i) {
            s_ring[destination + i] = s_dma[(read + i) & (DMA_FRAMES - 1U)];
        }
        uint32_t after = ((CM_DMA1->MONDAR0 - (uint32_t)s_dma) / sizeof(s_dma[0])) & (DMA_FRAMES - 1U);
        if (((after - pos) & (DMA_FRAMES - 1U)) + s_pending >= DMA_FRAMES) {
            stop_acquisition(now, SAMPLING_RESTART_COPY_OVERLAP);
            return;
        }
#endif
        s_state.frames += SAMPLING_HALF_FRAMES;
        s_pending -= SAMPLING_HALF_FRAMES;
    }
}

/**
 * @brief 原子读取 PPS、故障和录波纪元快照。
 * @param[out] state 接收快照，必须非空。
 */
void sampling_get_state(sampling_state_t *state)
{
    uint32_t key = os_lock();
    *state       = s_state;
    state->unread = s_gate.unread;
    state->suppressed = s_gate.suppressed;
    const uint64_t now = ticks_locked();
    const uint32_t per_ms = SAMPLING_TICK_HZ / 1000U;
    state->dead_ms = s_gate.ready_tick > now ? (uint32_t)((s_gate.ready_tick - now + per_ms - 1U) / per_ms) : 0U;
    os_unlock(key);
}

/**
 * @brief 提供同一硬件时基上的计数与 PPS 时间。
 * @param[out] capture 非空输出，由调用者持有，包含独立的 PPS 过载计数。
 */
void sampling_get_pps_capture(wired_pps_capture_t *capture)
{
    uint32_t key = os_lock();
    *capture     = (wired_pps_capture_t){.now_tick = ticks_locked(), .capture_tick = s_state.pps_tick, .count = s_state.pps_count, .overruns = s_state.capture_lost};
    os_unlock(key);
}

/**
 * @brief 返回与 PPS 输入捕获同源的本地微秒数。
 * @return 自 TMR6_2 启动的微秒数。
 */
uint64_t sampling_now_us(void)
{
    uint32_t key  = os_lock();
    uint64_t tick = ticks_locked();
    os_unlock(key);
    return tick / TICKS_PER_US;
}

/** @brief 拷贝后复核最早的样本是否被覆盖。单次最多一个发布块。 */
bool sampling_read_block(uint32_t epoch, uint64_t frame, uint32_t count, uint16_t *out)
{
    if (!out || !count || count > SAMPLING_HALF_FRAMES || epoch != s_state.epoch ||
        frame >= s_state.frames || count > s_state.frames - frame) return false;
    uint32_t index = (uint32_t)(frame % RING_FRAMES);
    for (uint32_t i = 0U; i < count; ++i) {
        out[i] = s_ring[index];
        if (++index == RING_FRAMES) index = 0U;
    }
    __DMB();
    uint16_t oldest;
    return sampling_read(epoch, frame, &oldest);
}

/**
 * @brief 读取当前纪元仍在录波环内的一个有效原始采样码。
 * @param[in] epoch 由采样状态快照取得。
 * @param[in] frame 当前纪元内从零开始的帧号。
 * @param[out] sample 非空输出指针，失败时不修改。
 * @retval true 成功。
 * @retval false 纪元不符、帧未提交或已被覆盖。
 */
bool sampling_read(uint32_t epoch, uint64_t frame, uint16_t *sample)
{
    if (sample == NULL || epoch != s_state.epoch || frame >= s_state.frames || s_state.frames - frame > RING_FRAMES) {
        return false;
    }
    const uint16_t value = s_ring[frame % RING_FRAMES];
#if ACQ_ADC_FAST
    /* DMA 已写入但尚未发布的样本也会覆盖最旧的帧。读取后复核实际游标。 */
    const uint32_t pos     = (CM_DMA1->MONDAR0 - (uint32_t)s_ring) / sizeof(s_ring[0]);
    const uint32_t advance = pos >= s_write ? pos - s_write : RING_FRAMES - s_write + pos;
    if (pos > RING_FRAMES || s_state.frames - frame + s_pending + advance > RING_FRAMES ||
        sampling_now_us() - s_last_poll / TICKS_PER_US >= RING_FRAMES * SAMPLING_TICKS_PER_FRAME / TICKS_PER_US) {
        return false;
    }
#endif
    *sample = value;
    return true;
}
