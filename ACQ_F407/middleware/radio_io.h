/**
 * @file radio_io.h
 * @brief 无线收发中间件：定时发送、接收窗口、队列与缓冲池
 * @details 业务协议只提交逻辑报文，由本模块按优先级选择控制/数据队列，在设备截止前
 *          提交给 radio_dev_t，并统一维护内存池所有权、设备代数、RX 回收和统计。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版，按软件设计方案 4.1 节和附录 A.1 建立。
 */
#ifndef RADIO_IO_H
#define RADIO_IO_H

#include "device/radio.h"

#include "message_queue.h"
#include "pool.h"

/** @brief 发送优先级类别；控制报文优先于数据报文。 */
typedef enum {
    IO_CLASS_CONTROL = 0, /**< 故障、确认、同步命令等控制报文。 */
    IO_CLASS_DATA = 1     /**< 波形、升级镜像等可延迟的数据。 */
} io_class_t;

/** @brief 队列中传递的定长描述符，报文体在内存池中。 */
typedef struct {
    uint16_t buffer_id;     /**< 对应内存池块编号，仅队列持有该引用。 */
    uint16_t len;           /**< 报文字节数。 */
    uint32_t token;         /**< 发送完成令牌。 */
    uint32_t generation;    /**< 受理时的设备代数。 */
    uint64_t not_before_us; /**< 最早发送时刻。 */
    uint64_t finish_by_us;  /**< 最晚完成时刻。 */
    uint64_t timestamp_us;  /**< RX 时间戳或完成时间戳。 */
    radio_tx_meta_t meta;   /**< 发送时的业务地址和逻辑消息号。 */
    uint16_t frame_type;    /**< RX 设备帧类型，发送项为零。 */
    uint8_t class_id;       /**< io_class_t 值。 */
    uint8_t quality;        /**< 接收时间戳质量。 */
    uint16_t reserved;      /**< 保持描述符对齐。 */
    status_t status;        /**< 完成结果，RX 入队时为 OK。 */
} io_item_t;

/** @brief 收发中间件使用的两个内存池。 */
typedef struct {
    pool_t *tx; /**< 发送块池，驱动借用至 TX 完成或停止成功。 */
    pool_t *rx; /**< 接收块池，交付给协议后由 radio_io_release() 归还。 */
} io_pools_t;

/** @brief 收发中间件使用的四个有界队列。 */
typedef struct {
    message_queue_t *ctrl_tx;    /**< 控制发送队列。 */
    message_queue_t *data_tx;    /**< 数据发送队列。 */
    message_queue_t *rx;         /**< 已接收报文描述符。 */
    message_queue_t *completion; /**< 发送完成或取消结果。 */
} io_queues_t;

/** @brief 领取的只读接收报文视图。 */
typedef struct {
    uint16_t id;            /**< RX 池块编号，归还 radio_io_release() 时使用。 */
    const uint8_t *data;    /**< 只读报文首地址，归还后失效。 */
    uint16_t len;           /**< 报文字节数。 */
    uint16_t frame_type;    /**< 设备定义的帧类型，供上层区分业务与紧凑帧。 */
    uint64_t timestamp_us;  /**< 驱动给出的本地接收时间。 */
    uint8_t quality;        /**< radio_stamp_quality_t 值。 */
    uint32_t generation;    /**< 接收时设备代数。 */
} io_rx_t;

/** @brief 发送完成或取消结果，只用于传输层计时与统计。 */
typedef struct {
    uint32_t token;         /**< 原发送请求令牌。 */
    uint64_t timestamp_us;  /**< 完成或取消时间。 */
    uint32_t generation;    /**< 完成时的设备代数。 */
    status_t status;        /**< 硬件完成结果或取消原因。 */
} io_tx_result_t;

/** @brief 收发中间件累计统计。 */
typedef struct {
    uint32_t queued;          /**< 已入队的发送描述符总数。 */
    uint32_t completed;       /**< 已产生完成结果的发送数。 */
    uint32_t expired;         /**< 到期未提交而取消的数量。 */
    uint32_t full;            /**< 队列或内存池满导致拒绝的次数。 */
    uint32_t overflows;       /**< RX 队列满或 RX 池满丢弃的数量。 */
    uint32_t phy_changes;     /**< 成功换档次数。 */
    uint32_t hardware_errors; /**< 设备错误事件数量。 */
} io_stats_t;

/** @brief 中间件实例，所有队列和池由板级静态提供。 */
typedef struct {
    radio_registry_t *reg;     /**< 设备注册表。 */
    radio_dev_t *dev;          /**< 当前绑定设备，未选择时为空。 */
    uint32_t generation;       /**< 每次初始化或切换设备后递增。 */
    io_pools_t pools;          /**< 收发缓冲池。 */
    io_queues_t queues;        /**< 四个有界队列。 */
    io_item_t pending;         /**< 队首尚未到启动时刻的发送项。 */
    bool pending_valid;        /**< pending 是否有效。 */
    uint32_t next_token;       /**< 下一个非零发送令牌。 */
    uint32_t tx_token;         /**< 当前在途发送令牌，零表示无在途。 */
    uint16_t tx_buffer;        /**< 当前在途发送占用的块编号。 */
    uint64_t tx_finish_us;     /**< 当前在途发送的最晚完成时刻。 */
    uint64_t window_close_us;  /**< 当前接收窗口终点。 */
    uint32_t window_token;     /**< 窗口令牌，区分换窗后到达的旧结束事件。 */
    bool window_active;        /**< 接收窗口是否已向设备提交。 */
    io_stats_t stats;          /**< 累计统计。 */
} radio_io_t;

/**
 * @brief 绑定预分配注册表、内存池和队列，不启动射频。
 * @param[out] io 待初始化对象。
 * @param[in] reg 启动期注册表。
 * @param[in] pools TX/RX 池，均需非空。
 * @param[in] queues 控制/数据/接收/完成队列，均需非空。
 * @retval OK 已绑定。
 * @retval EINVAL 任一依赖为空。
 * @note 不清空池和队列内容；调用者须保证它们在 io 生命周期内不被搬移。
 */
status_t radio_io_init(radio_io_t *io, radio_registry_t *reg,
                       const io_pools_t *pools, const io_queues_t *queues);

/**
 * @brief 选择、初始化并启用满足能力要求的无线设备。
 * @details 按“校验 -> 查找/沿用当前设备 -> 必要时初始化 -> 检查能力 -> 校验并配置 PHY
 *          -> 停止旧设备 -> 发布新设备”的顺序执行。成功后只清空窗口状态；本函数
 *          不申请窗口、不发送业务帧。
 * @param[in,out] io 已初始化中间件。
 * @param[in] name 注册名，空表示沿用当前设备。
 * @param[in] phy 目标 PHY；为空时不改配置。
 * @param[in] required 最低能力，可为空；返回的能力不足时保持原设备。
 * @retval OK 已绑定并配置。
 * @retval EAGAIN 名称未注册。
 * @retval EUNSUP 能力、频段或载荷不满足。
 * @retval EBUSY 当前有在途发送，禁止切换。
 * @retval EIO 设备初始化、配置或停止旧设备失败。
 * @warning 目标设备未 ready 时会调用驱动初始化；是否阻塞由驱动决定。当前 H21E
 *          F407 驱动只复位 Server 后立即返回，不等待 BOOT，因此成功不代表已经
 *          收到 BOOT。若设备初始化本身失败则返回错误，当前设备不会被替换。
 * @note 仅无线工作单元在启动或维护流程调用；成功后窗口仍需由 radio_io_window()
 *       申请，H21E 在 hd21e_step() 中按 boot_seen、窗口和 READY 条件发送。
 *       换代后旧事件按 generation 丢弃；设备初始化本身失败后当前应用不会自动重试。
 */
status_t radio_io_select(radio_io_t *io, const char *name,
                         const radio_phy_t *phy, const radio_caps_t *required);

/**
 * @brief 受理一帧定时发送并把报文复制到发送池。
 * @param[in,out] io 已绑定设备的中间件。
 * @param[in] frame 原始报文，容量为 len。
 * @param[in] len 报文字节数，不得超过设备最大载荷。
 * @param[in] class_id 发送优先级。
 * @param[in] due 最早开始与最晚完成期限。
 * @param[out] out_token 成功时写入非零令牌。
 * @retval OK 已入队。
 * @retval EBUSY 发送池或对应队列已满。
 * @retval EINVAL 参数、长度或期限无效。
 * @retval EAGAIN 尚未绑定设备。
 * @note 调用返回后可复用 frame；报文体由中间件持有到完成或取消。
 */
status_t radio_io_tx(radio_io_t *io, const uint8_t *frame, size_t len,
                     io_class_t class_id, const io_due_t *due, uint32_t *out_token);

/**
 * @brief 提交一帧携带业务地址和逻辑消息号的定时发送。
 * @param[in,out] io 已绑定设备的中间件。
 * @param[in] frame 业务报文，容量为 len。
 * @param[in] len 报文字节数。
 * @param[in] class_id 发送优先级。
 * @param[in] due 最早开始和最晚完成期限。
 * @param[in] meta 传输身份；空等价于 radio_io_tx() 的默认行为。
 * @param[out] out_token 成功时写入非零令牌。
 * @retval OK 已入队。
 * @retval EBUSY 发送池或对应队列已满。
 * @retval EINVAL 参数、长度或期限无效。
 * @retval EAGAIN 尚未绑定设备。
 * @note 该接口是 radio_io_tx() 的扩展；元数据在队列项中按值复制，驱动可据此构造
 *       与接收端一致的会话、地址和消息号，认证输入必须使用同一组字段。
 */
status_t radio_io_tx_meta(radio_io_t *io, const uint8_t *frame, size_t len,
                          io_class_t class_id, const io_due_t *due,
                          const radio_tx_meta_t *meta, uint32_t *out_token);

/**
 * @brief 向已绑定设备加入一个已授权的接收窗口。
 * @param[in,out] io 中间件。
 * @param[in] start_us 半开窗口起点。
 * @param[in] end_us 半开窗口终点。
 * @param[in] mask 上层节点掩码，设备原样携带。
 * @retval OK 窗口已提交。
 * @retval EINVAL 窗口为空或倒置。
 * @retval EAGAIN 尚未绑定设备。
 * @retval EIO 设备拒绝窗口。
 * @note 同一时间只保留一个活动窗口；新窗口覆盖旧窗口前由设备产生旧窗口结束事件。
 */
status_t radio_io_window(radio_io_t *io, uint64_t start_us, uint64_t end_us, uint8_t mask);

/**
 * @brief 推进收发状态：回收事件、到期取消、按队列优先级提交发送。
 * @param[in,out] io 中间件。
 * @param[in] now_us 当前本地单调微秒。
 * @param[in] budget 本次最多处理的队列项与事件数。
 * @return 下一次需要调用的本地期限，无期限返回 UINT64_MAX。
 * @note 任务上下文调用；不可在 ISR 调用，因为会访问设备总线和内存池。
 */
uint64_t radio_io_step(radio_io_t *io, uint64_t now_us, unsigned budget);

/**
 * @brief 领取一条接收报文并保留 RX 池块所有权。
 * @param[in,out] io 中间件。
 * @param[out] out 只读视图；成功后会占用一个 RX 池块。
 * @retval OK 已取得报文。
 * @retval EAGAIN 当前没有完整接收报文。
 * @retval EINVAL 参数为空或池块编号失效。
 * @note 调用方必须在使用完毕后调用 radio_io_release() 归还。
 */
status_t radio_io_take_rx(radio_io_t *io, io_rx_t *out);

/**
 * @brief 归还 radio_io_take_rx() 取得的接收池块。
 * @param[in,out] io 中间件。
 * @param[in] id 接收视图中的块编号。
 * @retval OK 已归还。
 * @retval EINVAL 编号非法、未借用或重复归还。
 * @note 归还后原数据指针失效；上层不得保留指向该块的指针。
 */
status_t radio_io_release(radio_io_t *io, uint16_t id);

/**
 * @brief 领取一条发送完成或取消结果。
 * @param[in,out] io 中间件。
 * @param[out] out 结果；没有时不变。
 * @retval OK 已取得。
 * @retval EAGAIN 当前没有完成结果。
 */
status_t radio_io_take_tx_result(radio_io_t *io, io_tx_result_t *out);

/**
 * @brief 读取收发中间件统计快照。
 * @param[in] io 中间件。
 * @param[out] out 统计。
 */
void radio_io_get_stats(const radio_io_t *io, io_stats_t *out);

/**
 * @brief 在维护流程中停止设备、换档并重新建立可用设备。
 * @param[in,out] io 中间件。
 * @param[in] phy 目标 PHY。
 * @param[in] deadline_us 完成切换的本地期限。
 * @retval OK 已切换到新档位。
 * @retval EBUSY 有在途发送或待发队列非空。
 * @retval ETIME 停止未能在期限内完成。
 * @retval EINVAL 参数非法或设备不支持目标 PHY。
 * @retval EIO 换档失败且恢复原档位也失败。
 * @note 成功后 generation 递增，旧发送事件将被丢弃。
 */
status_t radio_io_change_phy(radio_io_t *io, const radio_phy_t *phy, uint64_t deadline_us);

#endif
