/**
 * @file sampling.c
 * @brief TIM2、TIM3、ADC1 和 DMA2 的采样链
 * @details ISR 只做捕获和事件发布，CPU 负责把 DMA 数据转入 SRAM1 和 CCM。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "sampling.h"
#include "adc.h"
#include "tim.h"

#include <string.h>

enum {
    HALF_FRAMES       = SAMPLING_HALF_FRAMES,
    DMA_FRAMES        = 2U * HALF_FRAMES,
    SRAM_FRAMES       = 32768U,
    CCM_FRAMES        = 28672U,
    RING_FRAMES       = SRAM_FRAMES + CCM_FRAMES,
    TIM_HZ            = SAMPLING_TICK_HZ,
    SAMPLE_TICKS      = SAMPLING_TICKS_PER_FRAME,
    START_DELAY_TICKS = TIM_HZ / 100U,
    LOCAL_WAIT_TICKS  = TIM_HZ + TIM_HZ / 5U
};

/** @brief 中断更新捕获计数和 tick，主线程更新纪元及采样统计。 */
static volatile sampling_state_t s_state;
static volatile uint32_t s_timer_high;      /**< 仅 TIM2 IRQ 递增。 */
static volatile uint32_t s_pps_overruns;    /**< 仅 TIM2 IRQ 记录 CH2 捕获覆盖。 */
static volatile uint32_t s_dma_blocks;      /**< DMA 按完成顺序递增，重启时清零。 */
static volatile bool s_dma_failed;          /**< ADC/DMA 错误锁存，重启时清除。 */
static volatile bool s_capture_active;      /**< TIM2 中断已交给采样时间轴。 */
static uint32_t s_processed;                /**< 主线程已搬运的半区数。 */
static bool s_started;                      /**< 当前采样链已挂到硬件触发点。 */
static uint32_t s_wait_started;             /**< 主线程本次等待 PPS 的起点。 */
static uint32_t s_seen_pps;                 /**< 重启前已消费的 PPS 序号。 */
static volatile uint16_t s_dma[DMA_FRAMES]; /**< DMA 专用，只放普通 SRAM。 */
/** @brief 录波环的低逻辑地址段，主线程独占读写。 */
static uint16_t s_ring_sram[SRAM_FRAMES];
/** @brief 录波环的高逻辑地址段，只由 CPU 访问，当前纪元已提交范围内方可读取。 */
static uint16_t s_ring_ccm[CCM_FRAMES] __attribute__((section(".bss.acq_ccm")));
static uint16_t s_copy[HALF_FRAMES]; /**< 复制后先验证 DMA 所有权，再提交样本。 */

/**
 * @brief 使用 CubeMX 生成的输入通道启动硬件锁存和回绕事件。
 * @note TIM3 保持停止，TIM2 CH3 保持低电平，等待首次采样锚。
 */
void sampling_init(void)
{
    MODIFY_REG(htim2.Instance->CCMR2, TIM_CCMR2_OC3M, TIM_OCMODE_FORCED_INACTIVE);
    __HAL_TIM_CLEAR_FLAG(&htim2, TIM_FLAG_UPDATE | TIM_FLAG_CC1 | TIM_FLAG_CC2 |
                                     TIM_FLAG_CC1OF | TIM_FLAG_CC2OF);
    s_capture_active = true;
    __HAL_TIM_ENABLE_IT(&htim2, TIM_IT_UPDATE);

    if (HAL_TIM_IC_Start_IT(&htim2, TIM_CHANNEL_1) != HAL_OK ||
        HAL_TIM_IC_Start_IT(&htim2, TIM_CHANNEL_2) != HAL_OK) {
        Error_Handler();
    }

    s_wait_started = __HAL_TIM_GET_COUNTER(&htim2);
}

/**
 * @brief 读取当前扩展时间，并纳入尚未进入 ISR 的回绕。
 * @return 单调计数的 64 位快照。
 * @note 调用者已经屏蔽中断，读期间最多发生一次硬件回绕。
 */
static uint64_t read_tick_locked(void)
{
    uint32_t before  = htim2.Instance->CNT;
    uint32_t pending = htim2.Instance->SR & TIM_SR_UIF;
    uint32_t after   = htim2.Instance->CNT;
    uint32_t high    = s_timer_high;

    if (pending != 0U || after < before) {
        ++high;
    }

    return ((uint64_t)high << 32) | after;
}

/**
 * @brief 把捕获的低 32 位归属到当前计数所在周期或上一个周期。
 * @param[in] capture CCR 硬件锁存值。
 * @param[in] current ISR 读取的 CNT。
 * @param[in] high current 对应的回绕次数。
 * @return 对应输入边沿的 64 位计数。
 */
static uint64_t extend_capture(uint32_t capture, uint32_t current, uint32_t high)
{
    if (capture > current) {
        --high;
    }

    return ((uint64_t)high << 32) | capture;
}

/**
 * @brief 采集 CCR、回绕及过载事件，过载时弃用对应通道的捕获值。
 * @return 采样初始化取得 TIM2 所有权后为 true。
 * @note TIM2 高优先级中断，捕获标志由读取 CCR 清除。
 */
bool sampling_capture_irq(void)
{
    if (!s_capture_active) {
        return false;
    }

    uint32_t status = htim2.Instance->SR;
    uint32_t fault  = 0U;
    uint32_t pps    = 0U;

    if ((status & TIM_SR_CC1IF) != 0U) {
        fault = htim2.Instance->CCR1;
    }

    if ((status & TIM_SR_CC2IF) != 0U) {
        pps = htim2.Instance->CCR2;
    }

    uint32_t now    = htim2.Instance->CNT;
    uint32_t latest = htim2.Instance->SR;
    uint32_t lost   = (status | latest) & (TIM_SR_CC1OF | TIM_SR_CC2OF);
    uint32_t high   = s_timer_high;

    if ((status & TIM_SR_UIF) != 0U) {
        ++s_timer_high;
    }

    if (((status | latest) & TIM_SR_UIF) != 0U) {
        ++high;
        if ((status & TIM_SR_UIF) == 0U) {
            now = htim2.Instance->CNT;
        }
    }

    htim2.Instance->SR = ~(lost | (status & TIM_SR_UIF));
    if (lost != 0U) {
        ++s_state.capture_lost;
        s_pps_overruns += (lost & TIM_SR_CC2OF) != 0U;
    }

    if ((status & TIM_SR_CC1IF) != 0U && (lost & TIM_SR_CC1OF) == 0U) {
        s_state.fault_tick = extend_capture(fault, now, high);
        ++s_state.fault_count;
    }

    if ((status & TIM_SR_CC2IF) != 0U && (lost & TIM_SR_CC2OF) == 0U) {
        s_state.pps_tick = extend_capture(pps, now, high);
        ++s_state.pps_count;
    }

    return true;
}

/**
 * @brief 发布 HAL 回调确认的半区，拒绝乱序回调或上一事件覆盖。
 * @param[in] index 物理 DMA 半区索引，取 0 或 1。
 */
static void publish_half(uint32_t index)
{
    if ((s_dma_blocks & 1U) != index) {
        s_dma_failed = true;
        return;
    }

    ++s_dma_blocks;
}

/**
 * @brief ADC1 半传输回调发布物理低半区，搬运由主线程执行。
 * @param[in] adc HAL 报告事件的 ADC 句柄。
 */
void HAL_ADC_ConvHalfCpltCallback(ADC_HandleTypeDef *adc)
{
    if (adc == &hadc1) {
        publish_half(0U);
    }
}

/**
 * @brief ADC1 全传输回调发布物理高半区，DMA 继续写入低半区。
 * @param[in] adc HAL 报告事件的 ADC 句柄。
 */
void HAL_ADC_ConvCpltCallback(ADC_HandleTypeDef *adc)
{
    if (adc == &hadc1) {
        publish_half(1U);
    }
}

/**
 * @brief 把 ADC 过载或 DMA 错误标入当前采样纪元。
 * @param[in] adc HAL 报告错误的 ADC 句柄。
 */
void HAL_ADC_ErrorCallback(ADC_HandleTypeDef *adc)
{
    if (adc == &hadc1) {
        s_dma_failed = true;
    }
}

/** @brief 先关闭 TIM3 触发，再由 HAL 停止转换和 DMA，并撤销上一纪元。 */
static void stop_sampling(void)
{
    CLEAR_BIT(htim3.Instance->SMCR, TIM_SMCR_SMS);
    CLEAR_BIT(htim3.Instance->CR1, TIM_CR1_CEN);
    CLEAR_BIT(htim3.Instance->CCER, TIM_CCER_CC1E);
    MODIFY_REG(htim2.Instance->CCMR2, TIM_CCMR2_OC3M, TIM_OCMODE_FORCED_INACTIVE);

    if (HAL_ADC_Stop_DMA(&hadc1) != HAL_OK) {
        Error_Handler();
    }

    s_state.frames = 0U;
    s_started      = false;
    s_dma_blocks   = 0U;
    s_processed    = 0U;
    s_dma_failed   = false;
    s_wait_started = __HAL_TIM_GET_COUNTER(&htim2);
}

/**
 * @brief 通过生成的 ADC 句柄启动 DMA，并在比较沿到来前挂起 TIM3。
 * @param[in] start 计划的 TIM2 比较时刻。
 * @note HAL 调用期间允许 SysTick 及捕获中断运行，随后重新核对比较点。
 */
static void arm_sampling(uint64_t start)
{
    if (HAL_ADC_Start_DMA(&hadc1, (uint32_t *)(uintptr_t)s_dma, DMA_FRAMES) != HAL_OK) {
        Error_Handler();
    }

    uint32_t irq_state = __get_PRIMASK();

    __disable_irq();
    uint64_t now = read_tick_locked();

    if (start > now + SAMPLE_TICKS && (start >> 32) == (now >> 32)) {
        __HAL_TIM_SET_COUNTER(&htim3, 0U);
        __HAL_TIM_SET_COMPARE(&htim2, TIM_CHANNEL_3, (uint32_t)start);
        MODIFY_REG(htim3.Instance->SMCR, TIM_SMCR_SMS, TIM_SLAVEMODE_TRIGGER);
        SET_BIT(htim3.Instance->CCER, TIM_CCER_CC1E);
        MODIFY_REG(htim2.Instance->CCMR2, TIM_CCMR2_OC3M, TIM_OCMODE_PWM2);
        s_state.first_tick = start + SAMPLE_TICKS;
        ++s_state.epoch;
        s_started = true;
    }

    __set_PRIMASK(irq_state);
    if (!s_started) {
        stop_sampling();
    }
}

/** @brief 优先等下一次 PPS，等待超过 1.2 秒时使用本地计数安排首帧。 */
static void try_start(void)
{
    uint32_t irq_state = __get_PRIMASK();

    __disable_irq();
    uint64_t now   = read_tick_locked();
    uint64_t start = 0U;

    if (s_seen_pps != s_state.pps_count) {
        s_seen_pps = s_state.pps_count;
        start      = s_state.pps_tick + START_DELAY_TICKS;
    } else if ((uint32_t)now - s_wait_started >= LOCAL_WAIT_TICKS) {
        start = now + START_DELAY_TICKS;
    } else {
        /* 保持等待，避免把主线程轮询时刻当成 PPS。 */
    }

    __set_PRIMASK(irq_state);
    if (start > now + SAMPLE_TICKS && (start >> 32) == (now >> 32)) {
        arm_sampling(start);
    }
}

/**
 * @brief 校验 DMA 当前写入的是另一个半区，并拒绝边界附近的不确定状态。
 * @param[in] block 等待复制的半区序号。
 * @retval true DMA 当前不写入此半区。
 * @retval false DMA 已回到该半区或正切换边界。
 */
static bool can_copy(uint32_t block)
{
    uint32_t remaining = __HAL_DMA_GET_COUNTER(hadc1.DMA_Handle);

    if ((block & 1U) == 0U) {
        return remaining != 0U && remaining <= HALF_FRAMES;
    }

    return remaining > HALF_FRAMES;
}

/**
 * @brief 将一个经过所有权校验的半区写入跨 SRAM1、CCM 的逻辑环。
 * @note 帧计数为半区整倍数，各物理段大小也是半区整倍数。
 */
static void commit_block(void)
{
    uint32_t index        = s_state.frames % RING_FRAMES;
    uint16_t *destination = index < SRAM_FRAMES ? &s_ring_sram[index] : &s_ring_ccm[index - SRAM_FRAMES];

    memcpy(destination, s_copy, sizeof(s_copy));
    s_state.frames += HALF_FRAMES;
    ++s_processed;
}

/** @brief 拷贝完成后再次验证 DMA 位置和序号，确认样本未被覆盖后发布。 */
void sampling_service(void)
{
    uint32_t produced = s_dma_blocks;
    uint32_t pending  = produced - s_processed;

    if (s_dma_failed || pending > 1U || s_state.frames > UINT32_MAX - HALF_FRAMES) {
        stop_sampling();
        ++s_state.restarts;
        return;
    }

    if (!s_started) {
        try_start();
        return;
    }

    if ((htim3.Instance->SMCR & TIM_SMCR_SMS) != 0U &&
        (htim3.Instance->CR1 & TIM_CR1_CEN) != 0U) {
        CLEAR_BIT(htim3.Instance->SMCR, TIM_SMCR_SMS);
    }

    if (pending == 0U) {
        return;
    }

    uint32_t offset = (s_processed & 1U) * HALF_FRAMES;

    if (!can_copy(s_processed)) {
        s_dma_failed = true;
        return;
    }

    for (uint32_t i = 0U; i < HALF_FRAMES; ++i) {
        s_copy[i] = s_dma[offset + i];
    }

    if (s_dma_failed || s_dma_blocks != produced || !can_copy(s_processed)) {
        s_dma_failed = true;
        return;
    }

    commit_block();
}

/**
 * @brief 在同一临界区复制全部字段，避免分两次读到不同的 64 位捕获值。
 * @param[out] state 接收快照，必须非空。
 */
void sampling_get_state(sampling_state_t *state)
{
    uint32_t irq_state = __get_PRIMASK();

    __disable_irq();
    *state = s_state;
    __set_PRIMASK(irq_state);
}

/**
 * @brief 将最近有效 PPS 与当前计数放到同一个原子快照中。
 * @param[out] capture 非空输出，所有 tick 均为扩展 TIM2 计数。
 * @note 主循环调用；未处理的捕获覆盖也写入快照，避免用旧边沿建立同步。
 */
void sampling_get_pps_capture(wired_pps_capture_t *capture)
{
    uint32_t irq_state = __get_PRIMASK();
    __disable_irq();
    *capture = (wired_pps_capture_t){
        .now_tick = read_tick_locked(), .capture_tick = s_state.pps_tick, .count = s_state.pps_count, .overruns = s_pps_overruns + ((htim2.Instance->SR & TIM_SR_CC2OF) != 0U)};
    __set_PRIMASK(irq_state);
}

/**
 * @brief 将 TIM2 扩展计数原子快照换算为无线窗口所用的单调微秒。
 * @return 自定时器启动后的微秒，和捕获纪元采用相同换算基准。
 * @note 先释放中断，再执行 64 位换算，保护采样响应时间。
 */
uint64_t sampling_now_us(void)
{
    uint32_t irq_state = __get_PRIMASK();
    __disable_irq();
    uint64_t tick = read_tick_locked();
    __set_PRIMASK(irq_state);
    return tick / SAMPLING_TICK_HZ * 1000000U + tick % SAMPLING_TICK_HZ * 1000000U / SAMPLING_TICK_HZ;
}

/**
 * @brief 先检查纪元和保留范围，再以逻辑帧号定位物理存储段。
 * @param[in] epoch 由采样状态快照取得。
 * @param[in] frame 当前纪元内从零开始的帧号。
 * @param[out] sample 非空输出指针，失败时不修改。
 * @retval true 成功。
 * @retval false 纪元不符、帧未提交或已被覆盖。
 */
bool sampling_read(uint32_t epoch, uint32_t frame, uint16_t *sample)
{
    if (epoch != s_state.epoch || frame >= s_state.frames ||
        s_state.frames - frame > RING_FRAMES) {
        return false;
    }

    uint32_t index = frame % RING_FRAMES;

    *sample = index < SRAM_FRAMES ? s_ring_sram[index] : s_ring_ccm[index - SRAM_FRAMES];
    return true;
}
