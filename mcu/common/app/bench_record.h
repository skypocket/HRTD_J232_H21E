/**
 * @file bench_record.h
 * @brief 首轮台架本地故障录波
 * @details 以 sampling.h 导出的采样纪元和 TIM2 捕获建立录波索引。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#ifndef BENCH_RECORD_H
#define BENCH_RECORD_H

#include <stdint.h>

enum {
    BENCH_RECORD_PRE_FRAMES  = 2560U,
    BENCH_RECORD_POST_FRAMES = 5120U,
    BENCH_RECORD_FRAMES      = BENCH_RECORD_PRE_FRAMES + BENCH_RECORD_POST_FRAMES
};

typedef enum {
    BENCH_RECORD_EMPTY,
    BENCH_RECORD_PENDING,
    BENCH_RECORD_COMPLETE,
    BENCH_RECORD_GAP
} bench_record_state_t;

#ifdef HC32F460
typedef uint64_t record_frame_t;
#else
typedef uint32_t record_frame_t;
#endif

typedef struct {
    uint64_t event_tick;         /**< TIM2 CH1 捕获。 */
    uint64_t first_tick;         /**< 第一个保留样本的理论触发 tick。 */
    uint32_t epoch;              /**< 触发时有效的本地采样纪元。 */
    record_frame_t first_frame;        /**< 第一个样本在纪元中的帧号。 */
    record_frame_t trigger_frame;      /**< 事件之后第一个触发样本的纪元内帧号。 */
    uint32_t saved;              /**< 已冻结的连续样本数。 */
    uint32_t skipped_events;     /**< 主线程看到的未能冻结的捕获数量。 */
    uint32_t consumed_fault;     /**< 已处理的故障捕获序号。 */
    uint32_t restart_at_trigger; /**< 触发时的重启计数，重建纪元前即可识别间断。 */
    uint32_t state;              /**< bench_record_state_t 值。只有 COMPLETE 才有完整前后窗。 */
    uint16_t samples[BENCH_RECORD_FRAMES];
} bench_record_t;

/**
 * @brief 启动或推进一条台架录波。F460 的 1 MS/s 档每次最多拷贝八块，其余档最多一块。
 * @param[in,out] record 调用者持有的清零初始状态。运行中只保留最近完成的记录。
 * @note 和采样服务同在主线程。录波仅表示本地时间，调试器可读取记录对象。
 */
void bench_record_service(bench_record_t *record);

#endif
