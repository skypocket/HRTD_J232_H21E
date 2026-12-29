/**
 * @file radio_io.c
 * @brief 无线收发队列、内存池和定时窗口调度实现
 * @details 一次只向设备提交一笔发送；完成结果入队前先确认完成队列有空位，
 *          避免事件已取走却因队列满丢失完成记录。接收报文在事件处理时复制到
 *          RX 池块，再把块编号交给协议层，归还前块内容保持不变。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "radio_io.h"

#include <string.h>

/**
 * @brief 判断设备能力是否满足业务最低要求。
 * @param[in] caps 设备实际能力。
 * @param[in] required 业务要求，可为空。
 * @return 能力位、最大载荷和固定载荷均满足时为 true。
 * @note 不检查频段；频段由 PHY 配置和驱动 profile 校验。
 */
static bool capabilities_satisfy(const radio_caps_t *caps, const radio_caps_t *required)
{
    if (required == NULL) {
        return true;
    }

    if ((caps->features & required->features) != required->features ||
        caps->max_payload < required->max_payload) {
        return false;
    }

    return required->fixed_payload == 0U ||
           caps->fixed_payload == required->fixed_payload;
}

/**
 * @brief 取得下一个非零发送令牌。
 * @param[in,out] io 中间件。
 * @return 非零令牌；回绕跳过零值。
 */
static uint32_t next_token(radio_io_t *io)
{
    ++io->next_token;
    if (io->next_token == 0U) {
        ++io->next_token;
    }

    return io->next_token;
}

/**
 * @brief 将一笔发送完成结果入队。
 * @param[in,out] io 中间件。
 * @param[in] token 发送令牌。
 * @param[in] status 完成或取消结果。
 * @param[in] timestamp_us 完成时间。
 * @note 完成队列满时计数并保留块归属，避免在临界区或事件处理中丢所有权。
 */
static void report_completion(radio_io_t *io, uint32_t token, status_t status, uint64_t timestamp_us)
{
    io_item_t item = {
        .token        = token,
        .generation   = io->generation,
        .timestamp_us = timestamp_us,
        .status       = status};

    if (message_queue_put(io->queues.completion, &item) == OK) {
        ++io->stats.completed;
    } else {
        ++io->stats.full;
    }
}

/**
 * @brief 结束当前在途发送并归还其发送池块。
 * @param[in,out] io 中间件。
 * @param[in] status 结果状态。
 * @param[in] timestamp_us 完成时刻。
 * @note 只在 token 匹配时调用，调用后 tx_token 归零，驱动不再借用该块。
 */
static void retire_tx(radio_io_t *io, status_t status, uint64_t timestamp_us)
{
    uint32_t token  = io->tx_token;
    uint16_t buffer = io->tx_buffer;

    io->tx_token     = 0U;
    io->tx_buffer    = UINT16_MAX;
    io->tx_finish_us = 0U;
    report_completion(io, token, status, timestamp_us);
    (void)pool_put(io->pools.tx, buffer);
}

/**
 * @brief 把设备事件转换为队列结果和状态更新。
 * @param[in,out] io 中间件。
 * @param[in] event 已领出的设备事件。
 * @param[in] now_us 处理时刻，用于日志和完成时间。
 * @note 旧设备代数、非当前 TX 令牌的事件直接丢弃，避免切换或重试时的迟到事件
 *       污染新状态。
 */
static void handle_event(radio_io_t *io, const radio_event_t *event, uint64_t now_us)
{
    if (event->generation != io->generation) {
        return;
    }

    switch (event->kind) {
        case RADIO_EVENT_RX: {
            if (event->data_len > RADIO_MAX_PAYLOAD) {
                ++io->stats.overflows;
                break;
            }

            uint16_t id = 0U;
            void *block = NULL;

            if (event->data_len > 0U && event->data_len > io->pools.rx->block_size) {
                ++io->stats.overflows;
                break;
            }

            if (pool_take(io->pools.rx, &id, &block) != OK) {
                ++io->stats.overflows;
                break;
            }

            memcpy(block, event->data, event->data_len);
            io_item_t item = {
                .buffer_id    = id,
                .len          = event->data_len,
                .token        = event->token,
                .generation   = event->generation,
                .timestamp_us = now_us,
                .quality      = (uint8_t)event->stamp_quality,
                .frame_type   = event->frame_type,
                .status       = OK};

            if (message_queue_put(io->queues.rx, &item) != OK) {
                ++io->stats.overflows;
                (void)pool_put(io->pools.rx, id);
            }
            break;
        }
        case RADIO_EVENT_TX_DONE:
            if (io->tx_token != 0U && event->token == io->tx_token) {
                retire_tx(io, event->status, now_us);
            }
            break;
        case RADIO_EVENT_RX_END:
            if (event->token == 0U || event->token == io->window_token) {
                io->window_active   = false;
                io->window_close_us = 0U;
                io->window_token    = 0U;
            }
            break;
        case RADIO_EVENT_ERROR:
            ++io->stats.hardware_errors;
            if (io->tx_token != 0U) {
                retire_tx(io, event->status == OK ? EIO : event->status, now_us);
            }
            break;
        default:
            break;
    }
}

/**
 * @brief 消耗本次预算内的设备事件。
 * @param[in,out] io 中间件。
 * @param[in] now_us 当前时刻。
 * @param[in] budget 最多领取的事件数。
 * @note 每领取一条事件都在栈上复制一次；事件缓冲由驱动持有，不进入队列。
 */
static void drain_events(radio_io_t *io, uint64_t now_us, unsigned budget)
{
    for (unsigned i = 0U; i < budget; ++i) {
        radio_event_t event = {0};

        if (radio_take_event(io->dev, &event) != OK) {
            break;
        }

        handle_event(io, &event, now_us);
    }
}

/**
 * @brief 检查发送完成后是否有空间保存结果。
 * @param[in] io 中间件。
 * @return 完成队列尚有空位时为 true。
 * @note 该检查在提交设备前进行，使每次在途发送都有一条可写入的完成项。
 */
static bool completion_space(const radio_io_t *io)
{
    uint32_t used = 0U;

    message_queue_count(io->queues.completion, &used);
    return used < io->queues.completion->capacity;
}

/**
 * @brief 从队首取得待发项；先控制队列，再数据队列。
 * @param[in,out] io 中间件。
 * @return 取得一项时为 true，队列均空为 false。
 * @note 取出的项存于 io->pending_valid，未到期时不会被再次取出。
 */
static bool fetch_pending(radio_io_t *io)
{
    if (io->pending_valid) {
        return true;
    }

    if (message_queue_get(io->queues.ctrl_tx, &io->pending) != OK &&
        message_queue_get(io->queues.data_tx, &io->pending) != OK) {
        return false;
    }

    io->pending_valid = true;
    return true;
}

/**
 * @brief 检查待发项期限并在可提交时交给设备。
 * @param[in,out] io 中间件。
 * @param[in] now_us 当前时刻。
 * @note 提交失败或期限未到时保留 pending；过期时归还缓冲并产生 ETIME 结果。
 */
static void progress_pending(radio_io_t *io, uint64_t now_us)
{
    if (!fetch_pending(io) || io->tx_token != 0U) {
        return;
    }

    if (now_us > io->pending.finish_by_us) {
        uint32_t token  = io->pending.token;
        uint16_t buffer = io->pending.buffer_id;

        io->pending_valid = false;
        ++io->stats.expired;
        report_completion(io, token, ETIME, now_us);
        (void)pool_put(io->pools.tx, buffer);
        return;
    }

    if (now_us < io->pending.not_before_us) {
        return;
    }

    if (!completion_space(io)) {
        return;
    }

    void *data = pool_ptr(io->pools.tx, io->pending.buffer_id);

    if (data == NULL) {
        ++io->stats.hardware_errors;
        (void)pool_put(io->pools.tx, io->pending.buffer_id);
        report_completion(io, io->pending.token, EIO, now_us);
        io->pending_valid = false;
        return;
    }

    radio_tx_req_t request = {
        .data       = data,
        .len        = io->pending.len,
        .token      = io->pending.token,
        .generation = io->generation,
        .meta       = io->pending.meta,
        .due        = {
            .not_before_us = io->pending.not_before_us,
            .finish_by_us  = io->pending.finish_by_us}};
    status_t status = radio_submit_tx(io->dev, &request);

    if (status == OK) {
        io->tx_token      = io->pending.token;
        io->tx_buffer     = io->pending.buffer_id;
        io->tx_finish_us  = io->pending.finish_by_us;
        io->pending_valid = false;
        ++io->stats.queued;
    } else if (status == ETIME || status == EIO) {
        uint32_t token  = io->pending.token;
        uint16_t buffer = io->pending.buffer_id;

        io->pending_valid = false;
        if (status == ETIME) {
            ++io->stats.expired;
        } else {
            ++io->stats.hardware_errors;
        }
        report_completion(io, token, status, now_us);
        (void)pool_put(io->pools.tx, buffer);
    } else {
        /* 设备忙或暂时不可用，保留 pending 等下一次 step。 */
    }
}

/**
 * @brief 计算下一次需要调用的最早期限。
 * @param[in] io 中间件。
 * @return min(在途完成、待发开始、设备期限)；都不存在时返回 UINT64_MAX。
 */
static uint64_t next_deadline(const radio_io_t *io)
{
    uint64_t deadline = UINT64_MAX;

    if (io->tx_token != 0U && io->tx_finish_us < deadline) {
        deadline = io->tx_finish_us;
    }

    if (io->pending_valid && io->pending.not_before_us < deadline) {
        deadline = io->pending.not_before_us;
    }

    if (io->window_active && io->window_close_us != 0U &&
        io->window_close_us < deadline) {
        deadline = io->window_close_us;
    }

    return deadline;
}

/**
 * @brief 绑定静态资源，不启动设备。
 * @param[out] io 中间件对象。
 * @param[in] reg 注册表。
 * @param[in] pools 收发池。
 * @param[in] queues 四类队列。
 * @return OK；参数为空返回 EINVAL。
 * @note 不清空队列与池，调用者须先完成其初始化。
 */
status_t radio_io_init(radio_io_t *io, radio_registry_t *reg,
                       const io_pools_t *pools, const io_queues_t *queues)
{
    if (io == NULL || reg == NULL || pools == NULL || queues == NULL ||
        pools->tx == NULL || pools->rx == NULL ||
        queues->ctrl_tx == NULL || queues->data_tx == NULL ||
        queues->rx == NULL || queues->completion == NULL) {
        return EINVAL;
    }

    memset(io, 0, sizeof(*io));
    io->reg       = reg;
    io->pools     = *pools;
    io->queues    = *queues;
    io->tx_buffer = UINT16_MAX;
    return OK;
}

/**
 * @brief 选择、初始化并启用一个无线设备。
 * @details 处理顺序如下：
 *          1. 检查 io/注册表，并拒绝在途发送或待发项（EBUSY）；
 *          2. name 非空时按名字查找，空时沿用 io->dev；
 *          3. 目标设备未 ready 时调用 radio_init()；是否阻塞由驱动决定；
 *             当前 H21E F407 的 hd21e_init_device() 只复位 Server 并立即返回，
 *             不再等待 BOOT；BOOT 由后续 hd21e_step() 持续轮询接收；
 *          4. 查询并比较 required 能力；
 *          5. phy 非空时校验载荷、频率和速率，并写入设备；
 *          6. 切换到不同设备时先停止旧设备，再递增 generation；
 *          7. 发布 io->dev 并清空旧窗口状态。
 *
 *          本函数只选择/初始化设备，不发送 H21E 帧，也不打开无线窗口。
 *          窗口申请由调用者后续通过 radio_io_window() 完成，H21E 的实际发送由
 *          hd21e_step() 在 boot_seen、window_requested 和 READY 均成立时触发。
 *
 * @param[in,out] io 已初始化的中间件。
 * @param[in] name 设备名；为空表示沿用当前设备。
 * @param[in] phy 目标 PHY；为空表示不修改当前配置。
 * @param[in] required 最低能力；为空表示不检查能力要求。
 * @return OK 已绑定并配置；EAGAIN 未找到设备；EINVAL 参数或 PHY 无效；
 *         EUNSUP 能力/频段/载荷不满足；EBUSY 有在途发送；EIO 初始化或停止失败。
 * @note 失败时 io->dev 保持原值；若 radio_init 失败，目标设备不会被发布为当前设备。
 *       设备初始化本身失败后当前应用不会自动重试；收到 BOOT 不是 radio_io_select()
 *       成功的条件，成功也不代表 Server 已发出 BOOT，需另查 boot 状态。
 */
status_t radio_io_select(radio_io_t *io, const char *name,
                         const radio_phy_t *phy, const radio_caps_t *required)
{
    /* 1. 参数检查：未绑定注册表的中间件不能选择设备。 */
    if (io == NULL || io->reg == NULL) {
        return EINVAL;
    }

    /* 2. 有在途发送或待发项时禁止切换，避免旧设备的报文落入新设备。 */
    if (io->tx_token != 0U || io->pending_valid) {
        return EBUSY;
    }

    /* 3. name 为空时沿用当前设备；否则按注册名查找候选设备。 */
    radio_dev_t *candidate = io->dev;

    if (name != NULL) {
        status_t status = radio_find(io->reg, name, &candidate);

        if (status != OK) {
            return status;
        }
    }

    if (candidate == NULL) {
        return EAGAIN;
    }

    radio_caps_t caps = {0};

    /*
     * 4. 目标设备首次使用时初始化；是否阻塞由驱动决定。
     *    当前 H21E F407 的 hd21e_init_device 拉低再释放 NRST，延时后立即返回，
     *    不再等待 BOOT。radio_io_select 成功后 acq_app 的 s_radio_ready 为 true，
     *    主循环中的 hd21e_step 持续轮询 USART6，后续 BOOT 随时可置位 boot_seen。
     *    boot_seen 前驱动不会发送窗口/数据；s_radio_ready 不代表已经收到 BOOT。
     */
    if (!candidate->ready) {
        status_t status = radio_init(candidate);

        if (status != OK) {
            return status;
        }
    }

    status_t status = radio_caps(candidate, &caps);

    if (status != OK) {
        return status;
    }

    if (!capabilities_satisfy(&caps, required)) {
        return EUNSUP;
    }

    /* 5. 只在新 PHY 合法时配置设备，避免配置失败破坏当前设备。 */
    if (phy != NULL) {
        if (phy->payload_bytes > caps.max_payload || phy->frequency_hz == 0U ||
            phy->bitrate_bps == 0U) {
            return EINVAL;
        }

        status = radio_configure(candidate, phy);
        if (status != OK) {
            return status;
        }
    }

    /* 6. 设备切换前停止旧设备；旧设备事件按 generation 失效。 */
    if (io->dev != NULL && io->dev != candidate) {
        status = radio_stop(io->dev, UINT64_MAX);
        if (status != OK) {
            return status;
        }
        ++io->generation;
    }

    if (io->dev == NULL) {
        ++io->generation;
    }

    /* 7. 发布新设备并丢弃旧设备遗留的窗口状态。 */
    io->dev             = candidate;
    io->window_active   = false;
    io->window_close_us = 0U;
    io->window_token    = 0U;
    return OK;
}

/**
 * @brief 复制报文和传输身份到发送池并放入对应优先级队列。
 * @param[in,out] io 中间件。
 * @param[in] frame 源报文。
 * @param[in] len 长度。
 * @param[in] class_id 优先级。
 * @param[in] due 期限。
 * @param[in] meta 传输身份，空值表示使用全零默认身份。
 * @param[out] out_token 令牌。
 * @return 入队结果；期限倒置或过短保存返回 EINVAL，队列满返回 EBUSY。
 */
status_t radio_io_tx_meta(radio_io_t *io, const uint8_t *frame, size_t len,
                          io_class_t class_id, const io_due_t *due,
                          const radio_tx_meta_t *meta, uint32_t *out_token)
{
    if (io == NULL || frame == NULL || due == NULL || out_token == NULL ||
        class_id > IO_CLASS_DATA || len == 0U || len > RADIO_MAX_PAYLOAD ||
        due->finish_by_us < due->not_before_us) {
        return EINVAL;
    }

    if (io->dev == NULL) {
        return EAGAIN;
    }

    radio_caps_t caps = {0};

    if (radio_caps(io->dev, &caps) != OK || len > caps.max_payload ||
        (caps.fixed_payload != 0U && len != caps.fixed_payload)) {
        return EINVAL;
    }

    uint16_t id = 0U;
    void *block = NULL;

    if (pool_take(io->pools.tx, &id, &block) != OK) {
        ++io->stats.full;
        return EBUSY;
    }

    uint8_t *bytes = block;
    memcpy(bytes, frame, len);

    uint32_t token = next_token(io);
    io_item_t item = {
        .buffer_id     = id,
        .len           = (uint16_t)len,
        .token         = token,
        .generation    = io->generation,
        .not_before_us = due->not_before_us,
        .finish_by_us  = due->finish_by_us,
        .class_id      = (uint8_t)class_id,
        .status        = OK};
    if (meta != NULL) {
        item.meta = *meta;
    }
    message_queue_t *queue = class_id == IO_CLASS_CONTROL ? io->queues.ctrl_tx : io->queues.data_tx;

    if (message_queue_put(queue, &item) != OK) {
        (void)pool_put(io->pools.tx, id);
        ++io->stats.full;
        return EBUSY;
    }

    *out_token = token;
    return OK;
}

/**
 * @brief 以默认传输身份提交一帧定时发送。
 * @param[in,out] io 中间件。
 * @param[in] frame 源报文。
 * @param[in] len 长度。
 * @param[in] class_id 优先级。
 * @param[in] due 期限。
 * @param[out] out_token 令牌。
 * @return 与 radio_io_tx_meta() 相同；元数据全零，设备适配层按自身配置补全。
 */
status_t radio_io_tx(radio_io_t *io, const uint8_t *frame, size_t len,
                     io_class_t class_id, const io_due_t *due, uint32_t *out_token)
{
    return radio_io_tx_meta(io, frame, len, class_id, due, NULL, out_token);
}

/**
 * @brief 用独立令牌提交窗口，避免旧窗口结束事件清除新窗口。
 * @param[in,out] io 已选择设备的中间件，主循环调用。
 * @param[in] start_us 半开窗口起点，设备单调微秒。
 * @param[in] end_us 半开窗口终点，必须大于起点。
 * @param[in] mask 设备约定的窗口请求掩码。
 * @return 设备受理结果；失败时保留现有窗口的跟踪状态。
 */
status_t radio_io_window(radio_io_t *io, uint64_t start_us, uint64_t end_us, uint8_t mask)
{
    if (io == NULL || end_us <= start_us) {
        return EINVAL;
    }

    if (io->dev == NULL) {
        return EAGAIN;
    }

    radio_window_t window = {
        .start_us   = start_us,
        .end_us     = end_us,
        .token      = next_token(io),
        .generation = io->generation,
        .mask       = mask};
    status_t status = radio_open_rx(io->dev, &window);

    if (status != OK) {
        return status;
    }

    io->window_active   = true;
    io->window_close_us = end_us;
    io->window_token    = window.token;
    return OK;
}

/**
 * @brief 推进设备、事件和队列。
 * @param[in,out] io 中间件。
 * @param[in] now_us 当前时刻。
 * @param[in] budget 预算，必须大于零。
 * @return 下一次期限；未初始化或预算为零返回 UINT64_MAX。
 * @note 事件处理优先于待发项推进，先释放旧完成项和 RX 块，再提交新发送。
 */
uint64_t radio_io_step(radio_io_t *io, uint64_t now_us, unsigned budget)
{
    if (io == NULL || io->dev == NULL || budget == 0U) {
        return UINT64_MAX;
    }

    uint64_t device_deadline = radio_step(io->dev, now_us, budget);

    drain_events(io, now_us, budget);
    progress_pending(io, now_us);

    uint64_t deadline = next_deadline(io);

    if (device_deadline < deadline) {
        deadline = device_deadline;
    }

    return deadline;
}

/**
 * @brief 把队首 RX 描述符转换为只读视图。
 * @param[in,out] io 中间件。
 * @param[out] out 接收视图。
 * @return OK；队空为 EAGAIN；池块失效为 EINVAL。
 */
status_t radio_io_take_rx(radio_io_t *io, io_rx_t *out)
{
    if (io == NULL || out == NULL) {
        return EINVAL;
    }

    io_item_t item = {0};

    if (message_queue_get(io->queues.rx, &item) != OK) {
        return EAGAIN;
    }

    void *data = pool_ptr(io->pools.rx, item.buffer_id);

    if (data == NULL) {
        return EINVAL;
    }

    out->id           = item.buffer_id;
    out->data         = data;
    out->len          = item.len;
    out->frame_type   = item.frame_type;
    out->timestamp_us = item.timestamp_us;
    out->quality      = item.quality;
    out->generation   = item.generation;
    return OK;
}

/**
 * @brief 归还接收块。
 * @param[in,out] io 中间件。
 * @param[in] id 块编号。
 * @return 归还结果；编号越界或重复归还映射为 EINVAL。
 */
status_t radio_io_release(radio_io_t *io, uint16_t id)
{
    if (io == NULL || pool_put(io->pools.rx, id) != OK) {
        return EINVAL;
    }

    return OK;
}

/**
 * @brief 取得发送完成结果。
 * @param[in,out] io 中间件。
 * @param[out] out 结果。
 * @return OK 或 EAGAIN；参数为空返回 EINVAL。
 */
status_t radio_io_take_tx_result(radio_io_t *io, io_tx_result_t *out)
{
    if (io == NULL || out == NULL) {
        return EINVAL;
    }

    io_item_t item = {0};

    if (message_queue_get(io->queues.completion, &item) != OK) {
        return EAGAIN;
    }

    out->token        = item.token;
    out->timestamp_us = item.timestamp_us;
    out->generation   = item.generation;
    out->status       = item.status;
    return OK;
}

/**
 * @brief 复制全部统计字段。
 * @param[in] io 中间件。
 * @param[out] out 统计输出；参数为空时不操作。
 */
void radio_io_get_stats(const radio_io_t *io, io_stats_t *out)
{
    if (io == NULL || out == NULL) {
        return;
    }

    *out = io->stats;
}

/**
 * @brief 停机、初始化并切换 PHY，失败时尽量恢复旧配置。
 * @param[in,out] io 中间件。
 * @param[in] phy 目标配置。
 * @param[in] deadline_us 停止期限。
 * @return OK、EBUSY、ETIME、EINVAL 或 EIO。
 * @note 仅在没有在途发送时允许；切换成功后旧事件因 generation 不同被丢弃。
 */
status_t radio_io_change_phy(radio_io_t *io, const radio_phy_t *phy, uint64_t deadline_us)
{
    if (io == NULL || phy == NULL || io->dev == NULL) {
        return EINVAL;
    }

    if (io->tx_token != 0U || io->pending_valid) {
        return EBUSY;
    }

    uint32_t ctrl_used = 0U;
    uint32_t data_used = 0U;

    message_queue_count(io->queues.ctrl_tx, &ctrl_used);
    message_queue_count(io->queues.data_tx, &data_used);
    if (ctrl_used != 0U || data_used != 0U) {
        return EBUSY;
    }

    radio_phy_t old_phy = {0};
    bool have_old       = radio_get_phy(io->dev, &old_phy) == OK;
    status_t status     = radio_stop(io->dev, deadline_us);

    if (status != OK) {
        return status;
    }

    status = radio_init(io->dev);
    if (status != OK) {
        return EIO;
    }

    status = radio_configure(io->dev, phy);
    if (status == OK) {
        ++io->generation;
        ++io->stats.phy_changes;
        return OK;
    }

    if (!have_old) {
        return status;
    }

    if (radio_stop(io->dev, deadline_us) != OK || radio_init(io->dev) != OK ||
        radio_configure(io->dev, &old_phy) != OK) {
        return EIO;
    }

    return status;
}
