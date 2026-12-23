/** @file sampling.c @brief HC32 定时采样、PPS/故障锁存和录波环。 */
#include "main.h"
#include "sampling.h"
#include "device/os.h"
#include "hc32_ll.h"

enum {
    DMA_FRAMES = 1024U, /**< DMA 目的重复区上限，标称可缓存 40 ms。 */
    RING_FRAMES = 61440U,
    TICKS_PER_US = 16U,
    FIRST_DELAY = SAMPLING_TICK_HZ / 100U,
    LOCAL_WAIT = SAMPLING_TICK_HZ * 6U / 5U
};

static volatile sampling_state_t s_state; /**< 捕获 ISR 与任务共享的时标及采样纪元。 */
static volatile uint64_t s_overflow; /**< TMR6_2 已处理的 16 位溢出高位。 */
static volatile uint16_t s_dma[DMA_FRAMES] __attribute__((section(".bss.acq_dma"), aligned(4))); /**< ADC DMA 循环目标，按半字写入。 */
static uint16_t s_ring[RING_FRAMES]; /**< 软件录波环，保存原版 2.4 s 深度。 */
static uint64_t s_armed_at; /**< TMR6_1 硬件启动比较点。 */
static uint64_t s_wait_since; /**< 等待 PPS 的本地起始点。 */
static uint64_t s_last_progress; /**< 最后一次 ADC DMA 写入推进的观察时刻。 */
static uint64_t s_last_poll; /**< DMA 游标上次核对时刻。 */
static uint32_t s_seen_pps; /**< 最近一次用来布置启动点的 PPS 序号。 */
static uint32_t s_write; /**< 上次检查的 DMA 写入游标。 */
static uint32_t s_pending; /**< 当前未写入录波环的完整样本数。 */
static bool s_active; /**< DMA 与采样定时器已挂接。 */

/** @brief 读同一时基的扩展 tick，纳入尚未分发的计数溢出。 */
static uint64_t ticks_locked(void)
{
    uint32_t before = CM_TMR6_2->CNTER;
    bool overflow = (CM_TMR6_2->STFLR & TMR6_FLAG_OVF) != 0U;
    uint32_t now = CM_TMR6_2->CNTER;
    return s_overflow + ((overflow || now < before) ? 65536U : 0U) + now;
}

/** @brief 延长硬件计数器高位，计数范围每 65536 tick 进入本回调。 */
static void wrap_irq(void)
{
    TMR6_ClearStatus(CM_TMR6_2,TMR6_FLAG_OVF);
    s_overflow += 65536U;
}

/** @brief 将捕获的 16 位值匹配最近一圈，正确处理在回绕前锁存的边沿。 */
static uint64_t capture_tick(uint32_t low)
{
    uint64_t now = ticks_locked();
    return now - (uint16_t)((uint16_t)now - (uint16_t)low);
}

/** @brief 发布 PA9 PPS 的硬件锁存时刻。 */
static void pps_irq(void)
{
    uint32_t key = os_lock();
    uint32_t value = TMR6_GetCompareValue(CM_TMR6_2,TMR6_CMP_REG_A);
    TMR6_ClearStatus(CM_TMR6_2,TMR6_FLAG_MATCH_A);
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

/** @brief 发布 PB0 故障输入的硬件锁存时刻，任务据此寻找录波帧。 */
static void fault_irq(void)
{
    uint32_t key = os_lock();
    uint32_t value = TMR6_GetCompareValue(CM_TMR6_2,TMR6_CMP_REG_B);
    TMR6_ClearStatus(CM_TMR6_2,TMR6_FLAG_MATCH_B);
    s_state.fault_tick = capture_tick(value);
    ++s_state.fault_count;
    os_unlock(key);
}

/** @brief 将定时器事件映射到可编程 NVIC 向量，同优先级事件不嵌套。 */
static void bind_irq(IRQn_Type irq,en_int_src_t source,void (*callback)(void))
{
    stc_irq_signin_config_t cfg = { .enIntSrc=source,.enIRQn=irq,.pfnCallback=callback };
    if (INTC_IrqSignIn(&cfg) != LL_OK) {
        Error_Handler();
    }
    NVIC_ClearPendingIRQ(irq);
    NVIC_SetPriority(irq,1U);
    NVIC_EnableIRQ(irq);
}

/** @brief 配置 TMR6 硬件触发、ADC1 单次转换、DMA 请求和两路硬件捕获。 */
void sampling_init(void)
{
    FCG_Fcg0PeriphClockCmd(FCG0_PERIPH_DMA1 | FCG0_PERIPH_AOS,ENABLE);
    FCG_Fcg2PeriphClockCmd(FCG2_PERIPH_TMR6_1 | FCG2_PERIPH_TMR6_2,ENABLE);
    FCG_Fcg3PeriphClockCmd(FCG3_PERIPH_ADC1,ENABLE);
    DMA_Cmd(CM_DMA1,ENABLE);
    GPIO_AnalogCmd(GPIO_PORT_C,GPIO_PIN_00,ENABLE);
    GPIO_SetFunc(GPIO_PORT_A,GPIO_PIN_09,GPIO_FUNC_3);
    GPIO_SetFunc(GPIO_PORT_B,GPIO_PIN_00,GPIO_FUNC_3);
#if ACQ_SYSCLK_MHZ == 64
    const uint32_t timer_div = TMR6_CLK_DIV2;
#else
    const uint32_t timer_div = TMR6_CLK_DIV1;
#endif
    const stc_tmr6_init_t timer = {
        .u8CountSrc=TMR6_CNT_SRC_SW,
        .sw_count={ .u32ClockDiv=timer_div, .u32CountMode=TMR6_MD_SAWTOOTH, .u32CountDir=TMR6_CNT_UP },
        .u32PeriodValue=65535U
    };
    stc_tmr6_init_t sample_timer=timer;
    sample_timer.u32PeriodValue=SAMPLING_TICKS_PER_FRAME-1U;
    const stc_adc_init_t adc = { .u16ScanMode=ADC_MD_SEQA_SINGLESHOT,
        .u16Resolution=ADC_RESOLUTION_12BIT, .u16DataAlign=ADC_DATAALIGN_RIGHT };
    if (TMR6_Init(CM_TMR6_1,&sample_timer) != LL_OK ||
        TMR6_Init(CM_TMR6_2,&timer) != LL_OK || ADC_Init(CM_ADC1,&adc) != LL_OK) {
        Error_Handler();
    }
    TMR6_SetFunc(CM_TMR6_2,TMR6_CH_A,TMR6_PIN_CAPT_INPUT);
    TMR6_SetFunc(CM_TMR6_2,TMR6_CH_B,TMR6_PIN_CAPT_INPUT);
    TMR6_SetFilterClockDiv(CM_TMR6_2, TMR6_IO_PWMA, TMR6_FILTER_CLK_DIV64);
    TMR6_FilterCmd(CM_TMR6_2, TMR6_IO_PWMA, ENABLE);
    TMR6_HWCaptureCondCmd(CM_TMR6_2,TMR6_CH_A,TMR6_CAPT_COND_PWMA_RISING,ENABLE);
    TMR6_HWCaptureCondCmd(CM_TMR6_2,TMR6_CH_B,TMR6_CAPT_COND_PWMB_RISING,ENABLE);
    bind_irq(INT000_IRQn,INT_SRC_TMR6_2_OVF,wrap_irq);
    bind_irq(INT001_IRQn,INT_SRC_TMR6_2_GCMP_A,pps_irq);
    bind_irq(INT002_IRQn,INT_SRC_TMR6_2_GCMP_B,fault_irq);
    TMR6_ClearStatus(CM_TMR6_2,TMR6_FLAG_OVF | TMR6_FLAG_MATCH_A | TMR6_FLAG_MATCH_B);
    TMR6_IntCmd(CM_TMR6_2,TMR6_INT_OVF | TMR6_INT_MATCH_A | TMR6_INT_MATCH_B,ENABLE);
    TMR6_Start(CM_TMR6_2);
    ADC_ChCmd(CM_ADC1,ADC_SEQ_A,ADC_CH10,ENABLE);
    ADC_SetSampleTime(CM_ADC1,ADC_CH10,56U);
    ADC_DataRegAutoClearCmd(CM_ADC1,ENABLE);
    AOS_SetTriggerEventSrc(AOS_ADC1_0,EVT_SRC_TMR6_1_OVF);
    ADC_TriggerConfig(CM_ADC1,ADC_SEQ_A,ADC_HARDTRIG_EVT0);
    AOS_SetTriggerEventSrc(AOS_DMA1_0,EVT_SRC_ADC1_EOCA);
    AOS_SetTriggerEventSrc(AOS_TMR6_0,EVT_SRC_TMR6_2_GCMP_C);
    TMR6_HWStartCondCmd(CM_TMR6_1,TMR6_START_COND_EVT0,ENABLE);
}

/** @brief 保留旧采样接口，HC32 通过独立向量处理捕获。 */
bool sampling_capture_irq(void)
{
    return false;
}

/** @brief 停止触发，记录旧纪元失效原因及 DMA 服务间隔，再重新等待 PPS。 */
static void stop_acquisition(uint64_t now, sampling_restart_t reason)
{
    TMR6_HWStartCmd(CM_TMR6_1,DISABLE);
    TMR6_Stop(CM_TMR6_1);
    ADC_TriggerCmd(CM_ADC1,ADC_SEQ_A,DISABLE);
    (void)ADC_Stop(CM_ADC1);
    (void)DMA_ChCmd(CM_DMA1,DMA_CH0,DISABLE);
    DMA_ClearErrStatus(CM_DMA1,DMA_FLAG_TRANS_ERR_CH0 | DMA_FLAG_REQ_ERR_CH0);
    s_active=false;
    s_armed_at=0U;
    s_wait_since=now;
    s_state.frames=0U;
    s_state.restart_reason = reason;
    const uint64_t gap_us = reason == SAMPLING_RESTART_ARM ? 0U : (now - s_last_poll) / TICKS_PER_US;
    s_state.restart_gap_us = gap_us > UINT32_MAX ? UINT32_MAX : (uint32_t)gap_us;
    ++s_state.restarts;
}

/** @brief 先布置循环 DMA，再由捕获时基上的比较点启动采样定时器。 */
static bool arm_acquisition(uint64_t start)
{
    const stc_dma_init_t cfg={
        .u32SrcAddr=(uint32_t)&CM_ADC1->DR10, .u32DestAddr=(uint32_t)s_dma,
        .u32DataWidth=DMA_DATAWIDTH_16BIT, .u32BlockSize=1U, .u32DestAddrInc=DMA_DEST_ADDR_INC
    };
    const stc_dma_repeat_init_t repeat={.u32Mode=DMA_RPT_DEST,.u32DestCount=DMA_FRAMES};
    if (DMA_Init(CM_DMA1,DMA_CH0,&cfg) != LL_OK ||
        DMA_RepeatInit(CM_DMA1,DMA_CH0,&repeat) != LL_OK ||
        DMA_ChCmd(CM_DMA1,DMA_CH0,ENABLE) != LL_OK) {
        return false;
    }
    uint32_t key=os_lock();
    uint64_t now=ticks_locked();
    bool safe=start>now+SAMPLING_TICKS_PER_FRAME && start-now<65536U;
    if (safe) {
        TMR6_SetCountValue(CM_TMR6_1,0U);
        TMR6_SetCompareValue(CM_TMR6_2,TMR6_CMP_REG_C,(uint16_t)start);
        TMR6_HWStartCmd(CM_TMR6_1,ENABLE);
        ADC_TriggerCmd(CM_ADC1,ADC_SEQ_A,ENABLE);
        s_state.first_tick=start+SAMPLING_TICKS_PER_FRAME;
        ++s_state.epoch;
        s_write=0U;
        s_pending=0U;
        s_last_poll=start;
        s_last_progress=start;
        s_active=true;
    }
    os_unlock(key);
    return safe;
}

/** @brief 校验 DMA 游标并按顺序提交已就绪的 256 点块。 */
void sampling_service(void)
{
    wired_pps_capture_t capture;
    sampling_get_pps_capture(&capture);
    uint64_t now=capture.now_tick;
    if (!s_active) {
        if (capture.count != s_seen_pps) {
            s_seen_pps=capture.count;
            s_armed_at=capture.capture_tick+FIRST_DELAY;
        } else if (s_armed_at==0U && now-s_wait_since>=LOCAL_WAIT) {
            s_armed_at=now+FIRST_DELAY;
        }
        if (s_armed_at!=0U && s_armed_at<=now+SAMPLING_TICKS_PER_FRAME) {
            s_armed_at=now+FIRST_DELAY;
        }
        if (s_armed_at>now && s_armed_at-now<65536U && !arm_acquisition(s_armed_at)) {
            stop_acquisition(now, SAMPLING_RESTART_ARM);
        }
        return;
    }
    if (now<s_armed_at) {
        return;
    }
    TMR6_HWStartCmd(CM_TMR6_1,DISABLE);
    uint32_t pos=((CM_DMA1->MONDAR0-(uint32_t)s_dma)/sizeof(s_dma[0])) & (DMA_FRAMES-1U);
    if (pos != s_write) {
        s_last_progress=now;
    }
    s_pending+=(pos-s_write)&(DMA_FRAMES-1U);
    s_write=pos;
    sampling_restart_t reason = SAMPLING_RESTART_NONE;
    if (DMA_GetErrStatus(CM_DMA1, DMA_FLAG_TRANS_ERR_CH0 | DMA_FLAG_REQ_ERR_CH0) != RESET) {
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
    s_last_poll=now;
    /* 只处理本次游标快照覆盖的样本。DMA 后续写入的数据留到下次服务。 */
    while (s_pending >= SAMPLING_HALF_FRAMES) {
        if (s_state.frames > UINT32_MAX - SAMPLING_HALF_FRAMES) {
            stop_acquisition(now, SAMPLING_RESTART_COUNTER);
            return;
        }
        uint32_t read=(pos-s_pending)&(DMA_FRAMES-1U);
        uint32_t destination=s_state.frames%RING_FRAMES;
        for (uint32_t i=0U;i<SAMPLING_HALF_FRAMES;++i) {
            s_ring[destination+i]=s_dma[(read+i)&(DMA_FRAMES-1U)];
        }
        uint32_t after=((CM_DMA1->MONDAR0-(uint32_t)s_dma)/sizeof(s_dma[0])) & (DMA_FRAMES-1U);
        if (((after-pos)&(DMA_FRAMES-1U))+s_pending>=DMA_FRAMES) {
            stop_acquisition(now, SAMPLING_RESTART_COPY_OVERLAP);
            return;
        }
        s_state.frames+=SAMPLING_HALF_FRAMES;
        s_pending-=SAMPLING_HALF_FRAMES;
    }
}

/** @brief 原子读取 PPS、故障和录波纪元快照。 */
void sampling_get_state(sampling_state_t *state)
{
    uint32_t key=os_lock();
    *state=s_state;
    os_unlock(key);
}

/** @brief 提供同一硬件时基上的计数与 PPS 时间。 */
void sampling_get_pps_capture(wired_pps_capture_t *capture)
{
    uint32_t key=os_lock();
    *capture=(wired_pps_capture_t){.now_tick=ticks_locked(),.capture_tick=s_state.pps_tick,
        .count=s_state.pps_count,.overruns=s_state.capture_lost};
    os_unlock(key);
}

/** @brief 返回与 PPS 输入捕获同源的本地微秒数。 */
uint64_t sampling_now_us(void)
{
    uint32_t key=os_lock();
    uint64_t tick=ticks_locked();
    os_unlock(key);
    return tick/TICKS_PER_US;
}

/** @brief 读取当前纪元仍在录波环内的一个有效原始采样码。 */
bool sampling_read(uint32_t epoch,uint32_t frame,uint16_t *sample)
{
    if (epoch!=s_state.epoch || frame>=s_state.frames || s_state.frames-frame>RING_FRAMES) {
        return false;
    }
    *sample=s_ring[frame%RING_FRAMES];
    return true;
}

