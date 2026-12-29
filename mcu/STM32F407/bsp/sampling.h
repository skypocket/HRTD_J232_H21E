/**
 * @file sampling.h
 * @brief 台架采样环和捕获读出接口
 * @details 由 main.c 驱动服务函数，逻辑帧时标以当前纪元为基准。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#ifndef SAMPLING_H
#define SAMPLING_H

#include <stdbool.h>
#include <stdint.h>
#include "wired_pps.h"

enum {
    SAMPLING_TICK_HZ         = 76800000U,               /**< CubeMX TIM2 输入捕获计数频率。 */
    SAMPLING_PPS_TOLERANCE   = SAMPLING_TICK_HZ / 500U, /**< F407 整秒捕获容差 ±2 ms。 */
    SAMPLING_TICKS_PER_FRAME = 3000U,
    SAMPLING_HALF_FRAMES     = 256U
};

typedef struct {
    uint64_t pps_tick;     /**< 最近一次有效 PPS 捕获，单位为 TIM2 tick。 */
    uint64_t fault_tick;   /**< 最近一次有效故障输入捕获。 */
    uint64_t first_tick;   /**< 当前采样纪元的理论首触发时刻。 */
    uint32_t pps_count;    /**< 启动以来的有效 PPS 数。 */
    uint32_t fault_count;  /**< 启动以来的有效外部故障脉冲数。 */
    uint32_t capture_lost; /**< 输入捕获过载次数。 */
    uint32_t epoch;        /**< 启动采样时递增，跨纪元的帧号不可混用。 */
    uint32_t frames;       /**< 本纪元已提交样本数，环缓冲只保留最近 61440 帧。 */
    uint32_t restarts;     /**< DMA、ADC 或主线程处理超时引起的重启次数。 */
} sampling_state_t;

/**
 * @brief 启动 CubeMX 已配置的 TIM2 输入捕获和回绕事件，暂缓触发采样。
 * @note 在 CubeMX 完成 TIM2、TIM3、ADC1 和 DMA 初始化后调用一次，限主线程。
 */
void sampling_init(void);

/**
 * @brief 处理 TIM2 中断的统一快照，保留同时出现的捕获、回绕和过载事件。
 * @return 采样层已接管 TIM2 中断时为 true。
 * @note 由生成的 TIM2_IRQHandler 调用，必须先于通用 HAL 定时器分发。
 */
bool sampling_capture_irq(void);

/**
 * @brief 按 PPS 或本地计时启动采样，并搬运一个就绪的 DMA 半区。
 * @note 主线程循环调用，最迟须在下一半区完成前处理当前半区。
 */
void sampling_service(void);

/**
 * @brief 一致地读取当前状态和两路最近的捕获结果。
 * @param[out] state 接收快照，必须非空。
 * @note 仅主线程调用，读取时短暂屏蔽中断。
 */
void sampling_get_state(sampling_state_t *state);

/**
 * @brief 同步读取 TIM2 扩展计数与最近一次 PPS 捕获。
 * @param[out] capture 非空输出，由调用者持有，包含独立的 PPS 过载计数。
 * @note 仅采样初始化后由主循环调用，短暂关闭中断以取得一致快照。
 */
void sampling_get_pps_capture(wired_pps_capture_t *capture);

/**
 * @brief 读取与 PA1 捕获纪元同源的单调微秒。
 * @return 自 TIM2 启动的微秒数。
 * @note 采样初始化后在主循环调用，短临界区处理等待响应的计数器回绕。
 */
uint64_t sampling_now_us(void);

/**
 * @brief 读取当前纪元仍在环内的原始十二位样本。
 * @param[in] epoch 由采样状态快照取得。
 * @param[in] frame 当前纪元内从零开始的帧号。
 * @param[out] sample 非空输出指针，失败时不修改。
 * @retval true 成功。
 * @retval false 纪元不符、帧未提交或已被覆盖。
 * @note 仅和 sampling_service 在同一个主线程调用。
 */
bool sampling_read(uint32_t epoch, uint32_t frame, uint16_t *sample);

#endif
