/**
 * @file cmt2300a.h
 * @brief CMT2300A 射频设备接口与运行状态
 * @details 驱动通过 cmt_bus_ops_t 与板级三线总线解耦，主机测试可以注入寄存器替身。
 *          当前可执行档位仅 433.92 MHz、50 kbps、60 字节固定载荷；其它档位只提供
 *          描述，待射频配置工具生成并验证寄存器表后启用。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版，按 CMT2300A 分册和软件设计方案 3.2 节建立。
 */
#ifndef CMT2300A_H
#define CMT2300A_H

#include "device/radio.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** @brief 当前业务固定的空口载荷字节数。 */
enum {
    CMT2300A_PAYLOAD_BYTES = 60U
};

/** @brief CMT2300A 寄存器与 FIFO 访问回调，由板级 GPIO 总线实现。 */
typedef struct {
    void (*write_reg)(void *ctx, uint8_t address, uint8_t value);
    uint8_t (*read_reg)(void *ctx, uint8_t address);
    void (*write_fifo)(void *ctx, const uint8_t *src, size_t length);
    void (*read_fifo)(void *ctx, uint8_t *dst, size_t length);
    void (*delay_us)(void *ctx, uint32_t us);
    void *ctx; /**< 原样传给各回调的板级上下文。 */
} cmt_bus_ops_t;

/** @brief 一个射频档位的公开描述和内部寄存器表。 */
typedef struct {
    radio_profile_t info;     /**< 供上层查询的档位信息。 */
    const uint8_t *registers; /**< 从地址 0 开始的寄存器表，空表示尚未验证。 */
    uint16_t register_count;  /**< 寄存器表字节数，覆盖 0x00 至表尾。 */
} cmt_profile_t;

/** @brief 驱动实例配置。 */
typedef struct {
    const cmt_bus_ops_t *bus;      /**< 非空总线回调集合。 */
    const cmt_profile_t *profiles; /**< 可选外部档位表；空时使用内置表。 */
    uint16_t profile_count;        /**< 外部档位表项数；使用内置表时忽略。 */
    uint16_t fixed_payload;        /**< 固定载荷，必须等于 CMT2300A_PAYLOAD_BYTES。 */
    uint32_t wake_guard_us;        /**< 从休眠到可收发的最小提前量。 */
    uint32_t min_sleep_us;         /**< 短于该空闲时间时保持待机。 */
    uint32_t turnaround_us;        /**< 半双工切换的板级上限。 */
    uint32_t stamp_hz;             /**< 硬件捕获计数频率，未知为零。 */
    bool supports_rx_timer;        /**< 是否已验证芯片自主 RX 定时器。 */
} cmt2300a_config_t;

/** @brief 驱动内部模式。 */
typedef enum {
    CMT_MODE_STOPPED = 0,
    CMT_MODE_STANDBY = 1,
    CMT_MODE_RX      = 2,
    CMT_MODE_TX      = 3,
    CMT_MODE_SLEEP   = 4,
    CMT_MODE_ERROR   = 5
} cmt_mode_t;

/** @brief 驱动运行数据，可由调试器读取模式、计数和事件。 */
typedef struct {
    cmt_mode_t mode;                          /**< 当前硬件模式。 */
    radio_phy_t phy;                          /**< 当前生效的物理参数。 */
    bool phy_valid;                           /**< 是否完成过至少一次成功配置。 */
    uint16_t active_profile;                  /**< 当前档位在表内的索引。 */
    volatile uint32_t irq_flags;              /**< ISR 锁存的芯片中断标志。 */
    volatile uint64_t irq_ticks;              /**< ISR 锁存的硬件捕获计数。 */
    volatile uint32_t irq_count;              /**< ISR 累计转交次数。 */
    uint32_t consumed_irq;                    /**< 工作单元已消费的 ISR 次数。 */
    uint8_t tx_frame[CMT2300A_PAYLOAD_BYTES]; /**< 待发或发送中的完整载荷。 */
    uint16_t tx_len;                          /**< 载荷长度。 */
    uint32_t tx_token;                        /**< 发送令牌。 */
    uint32_t tx_generation;                   /**< 发送所属设备代数。 */
    io_due_t tx_due;                          /**< 发送期限。 */
    bool tx_pending;                          /**< 已受理、尚未装载到芯片。 */
    bool tx_active;                           /**< 已切换为 TX，正在等发送完成。 */
    uint64_t rx_start_us;                     /**< 当前接收窗口起点。 */
    uint64_t rx_end_us;                       /**< 当前接收窗口终点。 */
    uint32_t rx_token;                        /**< 接收窗口令牌。 */
    uint32_t rx_generation;                   /**< 接收窗口所属代数。 */
    uint8_t rx_mask;                          /**< 上层节点掩码。 */
    bool rx_window_valid;                     /**< 是否已有待执行接收窗口。 */
    bool rx_active;                           /**< 芯片是否处于 RX 计数窗口。 */
    radio_power_policy_t policy;              /**< 当前空闲策略。 */
    uint64_t next_window_us;                  /**< 下一业务窗口起点。 */
    uint64_t last_account_us;                 /**< 上次统计驻留时间的时刻。 */
    uint64_t wake_deadline_us;                /**< 计划唤醒时刻。 */
    uint64_t state_time_us[5];                /**< 停止/待机/RX/TX/休眠的累计微秒数。 */
    uint32_t wake_count;                      /**< 已完成唤醒次数。 */
    uint32_t wake_errors;                     /**< 唤醒失败次数。 */
    uint32_t sleep_count;                     /**< 进入休眠次数。 */
    uint32_t tx_errors;                       /**< 发送失败次数。 */
    uint32_t rx_overruns;                     /**< 接收 FIFO 覆盖或模式异常次数。 */
    radio_event_t events[RADIO_EVENT_DEPTH];  /**< 定长事件队列。 */
    uint8_t event_head;                       /**< 最旧事件下标。 */
    uint8_t event_tail;                       /**< 下一写入下标。 */
    uint8_t event_count;                      /**< 当前事件数。 */
} cmt2300a_data_t;

/**
 * @brief 把配置和运行数据绑定为一次无线设备实例。
 * @param[in,out] dev 待绑定的公开设备对象，名称可预先填写。
 * @param[in] config 只读配置，生命周期覆盖设备运行期。
 * @param[in,out] data 调用方拥有的运行数据，绑定后被清零。
 * @retval OK 已绑定，设备仍未就绪。
 * @retval EINVAL 指针为空、总线回调不完整或载荷不等于 60 字节。
 * @note 只做装配，不访问射频总线；radio_init() 才执行复位和寄存器装载。
 */
status_t cmt2300a_bind(radio_dev_t *dev, const cmt2300a_config_t *config,
                       cmt2300a_data_t *data);

/**
 * @brief 把板级 GPIO 中断锁存的芯片事件和计数转交驱动。
 * @param[in,out] dev 已绑定设备。
 * @param[in] irq 芯片中断标志位图。
 * @param[in] ticks 与中断同源的硬件捕获计数。
 * @note 可在 ISR 调用，只更新锁存字段，不访问总线；64 位计数的读写由 os_lock() 保护。
 */
void cmt2300a_irq_isr(radio_dev_t *dev, uint32_t irq, uint64_t ticks);

#endif
