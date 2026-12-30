/**
 * @file radio.h
 * @brief 无线设备统一操作表与公开接口
 * @details 业务和收发中间件只依赖本头文件。CMT2300A 与 HD-21E 各自提供
 *          radio_ops_t，通过板级注册表按名称选择，避免上层出现设备分支。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版，按软件设计方案 3.1 节和附录 A.1 建立。
 */
#ifndef HRTD_J232_RADIO_H
#define HRTD_J232_RADIO_H

#include "status.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** @brief 单次无线请求可携带的最大逻辑报文长度。 */
enum {
    RADIO_MAX_PAYLOAD  = 320,
    RADIO_NAME_MAX     = 16,
    RADIO_REGISTRY_MAX = 4,
    RADIO_EVENT_DEPTH  = 4
};

/** @brief 设备能力位，描述驱动实际支持而不只是芯片标称的能力。 */
enum {
    RADIO_FEATURE_HALF_DUPLEX = 1U << 0,
    RADIO_FEATURE_BROADCAST   = 1U << 1,
    RADIO_FEATURE_TIMED_TX    = 1U << 2,
    RADIO_FEATURE_TIMED_RX    = 1U << 3,
    RADIO_FEATURE_STAMP       = 1U << 4
};

/** @brief 无线事件类型。 */
typedef enum {
    RADIO_EVENT_RX      = 0, /**< 收到一帧，data/data_len 有效。 */
    RADIO_EVENT_TX_DONE = 1, /**< 请求的发送已经完成或失败，status 给出结果。 */
    RADIO_EVENT_RX_END  = 2, /**< 接收窗口结束，用于窗口状态回收。 */
    RADIO_EVENT_ERROR   = 3  /**< 设备错误，需要驱动恢复或上层停用。 */
} radio_event_kind_t;

/** @brief 时间戳来源质量。 */
typedef enum {
    RADIO_STAMP_INVALID   = 0,
    RADIO_STAMP_ESTIMATED = 1,
    RADIO_STAMP_HARDWARE  = 2
} radio_stamp_quality_t;

/** @brief 发送/接收的时序窗口，单位均为本地单调微秒。 */
typedef struct {
    uint64_t not_before_us; /**< 最早允许开始的时刻。 */
    uint64_t finish_by_us;  /**< 最晚允许完成的时刻，必须不早于 not_before。 */
} io_due_t;

/** @brief 设备能力快照。 */
typedef struct {
    uint16_t max_payload;   /**< 单帧可承载的最大有效载荷字节数。 */
    uint16_t fixed_payload; /**< 固定载荷长度，零表示变长。 */
    uint32_t features;      /**< RADIO_FEATURE_* 位图。 */
    uint32_t turnaround_us; /**< 半双工收发切换的板级上限。 */
    uint32_t stamp_hz;      /**< 硬件时间戳计数频率，未知为零。 */
} radio_caps_t;

/** @brief 当前实际生效的物理参数。 */
typedef struct {
    uint32_t frequency_hz;  /**< 载波频率。 */
    uint32_t bitrate_bps;   /**< 空口比特率。 */
    uint16_t payload_bytes; /**< 在该档位上配置的载荷长度。 */
    uint16_t profile_id;    /**< 档位编号。 */
    int8_t tx_power_dbm;    /**< 实际或最近一次写入的发射功率，能力未知时返回 EUNSUP。 */
} radio_phy_t;

/** @brief 可选配置档描述。 */
typedef struct {
    uint16_t id;              /**< 档位编号，与 radio_phy_t.profile_id 对应。 */
    const char *name;         /**< 用于 Shell 和日志的名称，生命周期为静态存储。 */
    uint32_t frequency_hz;    /**< 标称载频。 */
    uint32_t bitrate_bps;     /**< 标称速率。 */
    uint32_t deviation_hz;    /**< 频偏。 */
    uint32_t rx_bw_hz;        /**< 接收带宽。 */
    uint16_t packet_bytes;    /**< 空口固定载荷。 */
    int8_t power_min_dbm;     /**< 板级允许的最小发射功率。 */
    int8_t power_max_dbm;     /**< 板级允许的最大发射功率。 */
    uint32_t board_band_mask; /**< 板级匹配支持的频段位图。 */
} radio_profile_t;

/** @brief 空闲电源策略。 */
typedef enum {
    RADIO_POWER_KEEP_STANDBY = 0,
    RADIO_POWER_AUTO_SLEEP   = 1
} radio_power_mode_t;

/** @brief 无线休眠策略，由无线工作单元在业务窗口外设置。 */
typedef struct {
    radio_power_mode_t mode; /**< 自动休眠或始终保持待机。 */
    uint32_t wake_guard_us;  /**< 提前唤醒并重新配置的最小时间。 */
    uint32_t min_sleep_us;   /**< 短于该空闲时间时保持待机，避免唤醒开销倒挂。 */
} radio_power_policy_t;

/** @brief 收发与状态驻留统计。 */
typedef struct {
    radio_power_mode_t mode;   /**< 当前业务策略。 */
    uint64_t state_time_us[5]; /**< 停止/待机/接收/发送/休眠的累计驻留时间。 */
    uint32_t wake_count;       /**< 已完成唤醒的次数。 */
    uint32_t wake_errors;      /**< 唤醒期限或状态读回失败的次数。 */
    uint32_t sleep_count;      /**< 进入休眠的次数。 */
    uint32_t tx_errors;        /**< 发送超时或 FIFO 错误的次数。 */
} radio_power_stats_t;

/** 回执缺失时可重发的只读应答。零初始化及未识别策略一律不补发。 */
typedef enum {
    RADIO_RETRY_NONE,
    RADIO_RETRY_READ,
    RADIO_RETRY_OFFER
} radio_retry_t;

/** @brief 业务消息的传输身份，供需要会话和逻辑消息号的设备构造空口头。 */
typedef struct {
    uint16_t session;    /**< 业务会话号；零表示由设备适配层使用默认会话。 */
    uint8_t source;      /**< 源节点地址。 */
    uint8_t destination; /**< 目的节点地址；零为汇集端。 */
    uint16_t message_id; /**< 逻辑消息号；零表示由设备适配层分配。 */
    radio_retry_t retry_without_result; /**< 仅用于成功的幂等查询应答。 */
} radio_tx_meta_t;

/** @brief 定时发送请求，驱动借用 data 直到产生 TX_DONE、取消或 stop 成功。 */
typedef struct {
    const uint8_t *data;  /**< 报文首地址。 */
    uint16_t len;         /**< 报文字节数，不得超过当前 PHY 的载荷。 */
    uint32_t token;       /**< 调用方令牌，完成事件原样带回。 */
    uint32_t generation;  /**< 设备代数，用于丢弃旧代事件。 */
    radio_tx_meta_t meta; /**< 传输身份字段，零值时由设备适配层按默认配置生成。 */
    io_due_t due;         /**< 最早开始和最晚完成期限。 */
} radio_tx_req_t;

/** @brief 接收窗口请求。 */
typedef struct {
    uint64_t start_us;   /**< 半开窗口起点。 */
    uint64_t end_us;     /**< 半开窗口终点。 */
    uint32_t token;      /**< 窗口令牌。 */
    uint32_t generation; /**< 设备代数。 */
    uint8_t mask;        /**< 上层节点掩码，驱动原样携带以便协议核对。 */
} radio_window_t;

/** @brief 设备事件，带驱动在回收时复制的接收报文。 */
typedef struct {
    radio_event_kind_t kind;             /**< 事件类型。 */
    uint32_t token;                      /**< 发送令牌或窗口令牌。 */
    uint32_t generation;                 /**< 产生该事件的设备代数。 */
    status_t status;                     /**< 硬件操作结果。 */
    uint64_t ticks;                      /**< 硬件捕获计数，未捕获时为零。 */
    radio_stamp_quality_t stamp_quality; /**< ticks 可靠程度。 */
    int16_t rssi_dbm;                    /**< 接收信号强度，未知时为零。 */
    uint16_t data_len;                   /**< 接收报文有效字节数。 */
    uint16_t frame_type;                 /**< 设备定义的帧类型；HD-21E 填 UART 控制类型，其他设备为零。 */
    uint8_t data[RADIO_MAX_PAYLOAD];     /**< 接收报文副本；非 RX 事件内容无效。 */
} radio_event_t;

/** @brief 驱动操作表，所有成员都必须实现且不得为空。 */
typedef struct radio_dev radio_dev_t;
typedef struct radio_ops {
    status_t (*init)(radio_dev_t *dev);
    status_t (*caps)(const radio_dev_t *dev, radio_caps_t *out);
    status_t (*configure)(radio_dev_t *dev, const radio_phy_t *phy);
    status_t (*profile_get)(const radio_dev_t *dev, uint16_t index, radio_profile_t *out);
    status_t (*get_phy)(const radio_dev_t *dev, radio_phy_t *out);
    status_t (*submit_tx)(radio_dev_t *dev, const radio_tx_req_t *request);
    status_t (*open_rx)(radio_dev_t *dev, const radio_window_t *window);
    status_t (*set_power_policy)(radio_dev_t *dev, const radio_power_policy_t *policy);
    status_t (*idle_until)(radio_dev_t *dev, uint64_t now_us, uint64_t next_window_us);
    void (*get_power_stats)(const radio_dev_t *dev, radio_power_stats_t *out);
    uint64_t (*step)(radio_dev_t *dev, uint64_t now_us, unsigned budget);
    status_t (*take_event)(radio_dev_t *dev, radio_event_t *out);
    status_t (*stop)(radio_dev_t *dev, uint64_t deadline_us);
} radio_ops_t;

/** @brief 设备实例，配置和运行数据分别由板级和驱动持有。 */
typedef struct radio_dev {
    const char *name;       /**< 注册名，生命周期覆盖运行期。 */
    const void *config;     /**< 只读配置，驱动解释。 */
    void *data;             /**< 驱动运行数据。 */
    const radio_ops_t *api; /**< 操作表。 */
    bool ready;             /**< init 成功且 stop 尚未完成时为真。 */
} radio_dev_t;

/** @brief 启动期注册表，固定容量，不动态分配。 */
typedef struct {
    radio_dev_t *devices[RADIO_REGISTRY_MAX];
    uint32_t count;
} radio_registry_t;

/**
 * @brief 把设备加入注册表，失败时不改变设备就绪状态。
 * @param[in,out] reg 板级拥有的注册表。
 * @param[in] dev 名称和操作表完整的设备实例，生命周期覆盖注册期间。
 * @retval OK 已登记。
 * @retval EINVAL 参数为空、名称过长或重名。
 * @retval EBUSY 注册表已满。
 */
status_t radio_register(radio_registry_t *reg, radio_dev_t *dev);

/**
 * @brief 按名称查找设备。
 * @param[in] reg 已初始化的注册表。
 * @param[in] name 与注册名逐字节比较的非空字符串。
 * @param[out] out 成功时写入设备指针，失败时保持不变。
 * @retval OK 已找到。
 * @retval EAGAIN 没有同名设备。
 * @retval EINVAL 参数为空。
 */
status_t radio_find(const radio_registry_t *reg, const char *name, radio_dev_t **out);

/**
 * @brief 初始化设备并更新 ready 标志。
 * @param[in,out] dev 已注册设备。
 * @retval OK 驱动初始化成功。
 * @retval EINVAL 设备或操作表不完整。
 * @retval EIO 芯片、总线或配置装载失败，设备保持未就绪。
 */
status_t radio_init(radio_dev_t *dev);

/**
 * @brief 查询设备能力。
 * @param[in] dev 已初始化设备。
 * @param[out] out 能力快照。
 * @return 驱动状态；设备未就绪时返回 EAGAIN。
 */
status_t radio_caps(const radio_dev_t *dev, radio_caps_t *out);

/**
 * @brief 停止状态设置频率、速率、载荷和物理帧配置。
 * @param[in,out] dev 设备。
 * @param[in] phy 目标物理参数，载荷不得超过设备能力。
 * @return 驱动状态；不支持该组合时返回 EUNSUP，配置失败时返回 EIO。
 * @note 仅维护流程或初始化阶段调用；运行中换档应使用 radio_io_change_phy()。
 */
status_t radio_configure(radio_dev_t *dev, const radio_phy_t *phy);

/**
 * @brief 顺序查询支持的配置档。
 * @param[in] dev 设备。
 * @param[in] index 从零开始的档位索引。
 * @param[out] out 档位描述，失败时保持不变。
 * @retval OK 已返回一个档位。
 * @retval EAGAIN 索引超出表尾。
 */
status_t radio_profile_get(const radio_dev_t *dev, uint16_t index, radio_profile_t *out);

/**
 * @brief 读取当前生效的物理参数。
 * @param[in] dev 设备。
 * @param[out] out 实际 PHY；失败时保持不变。
 * @return 驱动状态；未配置时返回 EAGAIN。
 */
status_t radio_get_phy(const radio_dev_t *dev, radio_phy_t *out);

/**
 * @brief 提交一条定时发送请求。
 * @param[in,out] dev 设备。
 * @param[in] request 报文和期限；驱动借用 data 至完成事件或被取消。
 * @retval OK 已受理，调用方可继续使用原始缓冲前仍需等待完成。
 * @retval EBUSY 设备内部只有一笔在途请求。
 * @retval ETIME 请求的开始或完成期限已经不可达。
 * @note 必须在任务上下文调用，ISR 不得直接提交无线报文。
 */
status_t radio_submit_tx(radio_dev_t *dev, const radio_tx_req_t *request);

/**
 * @brief 安排一个接收窗口。
 * @param[in,out] dev 设备。
 * @param[in] window 半开窗口及令牌。
 * @return 驱动状态；同一时间只接受一个活动窗口，替换时旧窗口产生 RX_END。
 */
status_t radio_open_rx(radio_dev_t *dev, const radio_window_t *window);

/**
 * @brief 设置空闲电源策略。
 * @param[in,out] dev 设备。
 * @param[in] policy 新策略；仅对后续空闲生效，不立即中断当前收发。
 * @return 驱动状态。
 */
status_t radio_set_power_policy(radio_dev_t *dev, const radio_power_policy_t *policy);

/**
 * @brief 通知设备下一个业务窗口，用于决定空闲时进入休眠还是待机。
 * @param[in,out] dev 设备。
 * @param[in] now_us 当前单调微秒。
 * @param[in] next_window_us 下一计划窗口起点；等于 now_us 表示立即恢复。
 * @return 驱动状态；设备正在收发时返回 EBUSY，由调用方等到窗口结束再通知。
 */
status_t radio_idle_until(radio_dev_t *dev, uint64_t now_us, uint64_t next_window_us);

/**
 * @brief 读取电源与错误统计，不会阻塞或访问总线。
 * @param[in] dev 设备。
 * @param[out] out 统计快照，允许为空以只清除无需等待的统计缓存。
 */
void radio_get_power_stats(const radio_dev_t *dev, radio_power_stats_t *out);

/**
 * @brief 推进设备状态机，处理定时、FIFO、中断和故障恢复。
 * @param[in,out] dev 设备。
 * @param[in] now_us 当前单调微秒。
 * @param[in] budget 本次最多处理的事件或传输项数，必须大于零。
 * @return 下一次需要调用的本地期限，无期限返回 UINT64_MAX。
 */
uint64_t radio_step(radio_dev_t *dev, uint64_t now_us, unsigned budget);

/**
 * @brief 领取一条设备事件。
 * @param[in,out] dev 设备。
 * @param[out] out 事件副本，失败时保持不变。
 * @retval OK 已取出一条事件。
 * @retval EAGAIN 当前没有事件。
 */
status_t radio_take_event(radio_dev_t *dev, radio_event_t *out);

/**
 * @brief 停止收发并释放借用缓冲。
 * @param[in,out] dev 设备。
 * @param[in] deadline_us 硬件停止的本地期限。
 * @return 驱动状态；失败时驱动继续保留借用缓冲，调用方不得释放或复写。
 */
status_t radio_stop(radio_dev_t *dev, uint64_t deadline_us);

#endif
