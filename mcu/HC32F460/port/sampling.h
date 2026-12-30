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
#include "adc_config.h"

enum {
    SAMPLING_TICK_HZ         = 16000000U,               /**< Timer6 采样与捕获共用的标称计数频率。 */
    SAMPLING_PPS_TOLERANCE   = SAMPLING_TICK_HZ / 125U, /**< 台架 PPS 整秒容差 ±8 ms。 */
    SAMPLING_TICKS_PER_FRAME = SAMPLING_TICK_HZ / ACQ_ADC_RATE_HZ,
    SAMPLING_HALF_FRAMES     = 256U,
    AUX_CHANNELS             = 4U,
    AUX_FRAMES               = 512U,
    AUX_PRE                  = 128U
};

/** @brief 采样任务记录的最近一次重启原因。 */
typedef enum {
    SAMPLING_RESTART_NONE,
    SAMPLING_RESTART_ARM,
    SAMPLING_RESTART_STALL,
    SAMPLING_RESTART_POLL_GAP,
    SAMPLING_RESTART_BACKLOG,
    SAMPLING_RESTART_DMA,
    SAMPLING_RESTART_COUNTER,
    SAMPLING_RESTART_COPY_OVERLAP,
    SAMPLING_RESTART_CLOCK
} sampling_restart_t;

typedef struct {
    uint64_t pps_tick;                 /**< 最近一次有效 PPS 捕获，单位为 TMR6_2 tick。 */
    uint64_t fault_tick;               /**< 最近一次有效故障输入捕获。 */
    uint64_t first_tick;               /**< 当前采样纪元的理论首触发时刻。 */
    uint32_t pps_count;                /**< 启动以来的有效 PPS 数。 */
    uint32_t fault_count;              /**< 启动以来的有效外部故障脉冲数。 */
    uint32_t capture_lost;             /**< 输入捕获过载次数。 */
    uint32_t epoch;                    /**< 启动采样时递增，跨纪元的帧号不可混用。 */
    uint64_t frames;                   /**< 本纪元已提交样本数，环缓冲只保留最近 61440 帧。 */
    uint32_t restarts;                 /**< 采样重启总次数，含动态档的计划切换。 */
    uint64_t pps_period_ticks;         /**< 最近两次通过去毛刺检查的 PPS 间隔。 */
    uint32_t pps_rejected;             /**< 被半秒间隔门限滤除的重复上升沿数。 */
    sampling_restart_t restart_reason; /**< 最近一次采样重启原因。 */
    uint32_t restart_gap_us;           /**< 发生重启时距上次服务的标称微秒数。 */
    uint32_t suppressed; /**< 录波未读或在死区时拒绝的触发次数。 */
    uint32_t unread;
    uint32_t dead_ms;
    uint32_t dma_flags; /**< 最近 ADC1 错误中断的 INTSTAT0，清标志前取样。 */
    uint32_t dma_position; /**< 中断入口时的 DMA 目标位置，以样本为单位。 */
    uint32_t dma_left; /**< 中断入口时的剩余传输数。 */
    uint32_t dma_error; /**< 最近的 DMA 故障来源，1 为 ADC1，2 为 ADC2，3 为主环地址越界。 */
} sampling_state_t;

/**
 * @brief 配置 TMR6_2 输入捕获和回绕事件，暂缓触发采样。
 * @note 板级时钟就绪后由主线程调用一次，后续由 sampling_service 启动采样。
 */
void sampling_init(void);
#if ACQ_BENCH_BOOST
/** 主循环切换 HCLK，成功后仅可读取已冻结的环，须配对调用 sampling_switch_end。 */
bool sampling_switch_begin(bool high, uint32_t consumed);
void sampling_switch_end(void);
uint32_t sampling_switch_count(void);
#endif

/** @brief 主循环读取五路趋势点。 @param[out] values 主通道和四路辅通道。 @return 两个环均有近期数据。 */
bool sampling_preview(uint16_t values[5]);

/** @brief 主循环取最近故障的 ADC2 交织快照。 @param[in] tick 对应故障捕获时刻。 @return 未完成或已失效时为空，借用至下轮采样服务。 */
const uint16_t *sampling_aux_record(uint64_t tick);
/** @brief 查询对应快照的慢通道相位。 @param[in] tick 故障 tick。 @return 慢通道首个后窗点延迟加一，零表示四路均为原速。 */
uint16_t sampling_slow_phase(uint64_t tick);

/**
 * @brief 按 PPS 或本地计时启动采样，并发布 DMA 中已就绪的 256 点块。
 * @note 主线程循环调用，单次只处理游标快照内已完成的块。
 */
void sampling_service(void);
/** @brief 成批冻结已提交的连续样本。返回 false 时调用方丢弃整块。 */
bool sampling_read_block(uint32_t epoch, uint64_t frame, uint32_t count, uint16_t *out);
/** @brief 调试口用同一时基触发真实 ADC 环的录波，未就绪时返回零。 */
uint32_t sampling_test_trigger(uint32_t consumed, bool busy);

/** @brief 升级前同时停止两组触发，退出维护时重建采样纪元。 @param[in] active 是否暂停。 */
void sampling_maintenance(bool active);
/** 只释放匹配的记录，触发时设定的死区保持有效。 */
void sampling_release_record(uint32_t id, uint64_t tick);

/**
 * @brief 一致地读取当前状态和两路最近的捕获结果。
 * @param[out] state 接收快照，必须非空。
 * @note 仅主线程调用，读取时短暂屏蔽中断。
 */
void sampling_get_state(sampling_state_t *state);

/**
 * @brief 同步读取 TMR6_2 扩展计数与最近一次 PPS 捕获。
 * @param[out] capture 非空输出，由调用者持有，包含独立的 PPS 过载计数。
 * @note 仅采样初始化后由主循环调用，短暂关闭中断以取得一致快照。
 */
void sampling_get_pps_capture(wired_pps_capture_t *capture);

/**
 * @brief 读取与 PA9 捕获纪元同源的单调微秒。
 * @return 自 TMR6_2 启动的微秒数。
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
bool sampling_read(uint32_t epoch, uint64_t frame, uint16_t *sample);

#endif
