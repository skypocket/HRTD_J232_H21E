/** @file radio_timing.h @brief 发送时间窗与回执策略，供设备和传输会话共用。 */
#ifndef HRTD_J232_RADIO_TIMING_H
#define HRTD_J232_RADIO_TIMING_H

#include <stdint.h>

/** @brief 发送/接收的时序窗口，单位均为本地单调微秒。 */
typedef struct {
    uint64_t not_before_us; /**< 最早允许开始的时刻。 */
    uint64_t finish_by_us;  /**< 最晚允许完成的时刻，必须不早于 not_before。 */
} io_due_t;

/** 仅允许同一帧的只读录波通知、目录查询和读块应答补发。零初始化及未识别策略一律不补发。 */
typedef enum {
    RADIO_RETRY_NONE,
    RADIO_RETRY_READ,
    RADIO_RETRY_OFFER,
    RADIO_RETRY_NOTICE
} radio_tx_policy_t;

#endif
