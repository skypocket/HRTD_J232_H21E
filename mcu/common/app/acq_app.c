/**
 * @file acq_app.c
 * @brief 采集主控共用的台架运行入口
 * @details 由生成代码负责 GPIO、时钟和 DMA 配置，由此处调度采样与录波。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "acq_app.h"
#include "j232_transfer.h"
#ifdef HC32F460
#include "transfer.h"
#if ACQ_BENCH_BOOST
#include "main.h"
#endif
#include "settings.h"
#include "hrtd_j232_version.h"
#include "update.h"
#else
static j232_identity_t acq_identity(void) { return (j232_identity_t)J232_FACTORY_ID; }
#endif
#include "j232_endian.h"
#include "acq_business.h"
#include "business_frame.h"
#include "bench_record.h"
#include "debug_shell.h"
#include "hd21e_f407.h"
#include "h21e_wire.h"
#include "priv_ledger.h"
#include "radio_io.h"
#include "sampling.h"
#include "slot.h"
#include "status_led.h"
#include "board/acq_board.h"
#if defined(ACQ_UART_TX_COMPARE)
#include "uart_tx_bench.h"
#endif

#include <stdio.h>
#include <string.h>

/** @brief 单实例故障记录，由主线程写入，供调试器和台架读取。 */
static bench_record_t s_bench_record;
static acq_business_t s_business; /**< 接收业务解析、事务和应答状态。 */
static status_led_t s_status_led; /**< 主循环独占的用户灯状态。 */
static uint32_t s_led_update_ms;  /**< 最近一次刷新用户灯的 HAL 毫秒节拍。 */

#if CONFIG_TEST_WIRED_PPS
/*
 * 台架当前让采集主控自行锁相，秒号只在本机递增，不要求与 Client 一致。
 * 后续通过 UART 读取自研 PPS 模块时，再由模块提供绝对秒号/时间域。
 */
enum {
    ACQ_PPS_AUTO_DOMAIN       = 2U,
    ACQ_PPS_AUTO_FIRST_SECOND = 0U
};

static wired_pps_t s_wired_pps;                         /**< 主循环独占的台架 PPS 秒号关联。 */
static slot_t s_wired_slots;                            /**< 使用 TIM2 本地微秒坐标的时隙状态。 */
static uint8_t s_plan_frame[BUSINESS_PLAN_UPLOAD_SIZE]; /**< 本轮首个计划的原始字段。 */
static uint8_t s_plan_length;                           /**< 已保存计划字段的字节数。 */
static bool s_plan_conflict;                            /**< 同轮收到冲突计划后保持闭锁至换轮。 */

/**
 * @brief 清除旧时隙纪元并以 PA1 当前捕获计数重新布防。
 * @param[in] time_domain 共同时间域；显式请求由业务命令指定，自动锁相时为本地默认值。
 * @param[in] first_second 布防后首条上升沿的共同秒号。
 * @return OK 已布防；配置校验失败时返回 EINVAL 并保留旧状态。
 * @note 台架主循环或初始化调用。周期容差包含本地时钟和 PPS 源的偏差。
 */
static status_t arm_wired_pps(uint16_t time_domain, uint32_t first_second)
{
    wired_pps_capture_t capture = {0};
    sampling_get_pps_capture(&capture);
    const wired_pps_timing_t timing = {
        .tick_hz   = SAMPLING_TICK_HZ,
        .tolerance = SAMPLING_PPS_TOLERANCE};
    status_t status = wired_pps_arm(&s_wired_pps, &capture, timing, time_domain, first_second);
    if (status == OK) {
        const timing_epoch_t unlocked = {0};
        (void)slot_update_pps(&s_wired_slots, &unlocked);
        s_plan_conflict = false;
    }
    return status;
}

/**
 * @brief 在主循环把连续边沿或失锁事件交给时隙模块。
 * @note 每条硬件边沿只提交一次，避免同一轮重复更新时清除已经安装的计划。
 *       PPS 持续输入时自动锁定；失锁后自动以本地默认秒号重新布防，不依赖
 *       TEST_PPS_ARM 或 Client 的秒号。
 */
static void service_wired_pps(void)
{
    wired_pps_capture_t capture = {0};
    timing_epoch_t epoch        = {0};

    if (!s_wired_pps.armed) {
        (void)arm_wired_pps(ACQ_PPS_AUTO_DOMAIN, ACQ_PPS_AUTO_FIRST_SECOND);
        return;
    }

    sampling_get_pps_capture(&capture);
    if (wired_pps_take_epoch(&s_wired_pps, &capture, &epoch) == OK) {
        (void)slot_update_pps(&s_wired_slots, &epoch);
        s_plan_conflict = false;
    }
}

/**
 * @brief 解析计划的会话、共同秒、模式和掩码，再安装扩展无线窗口。
 * @param[in] rx 非空的 COMPACT_RX 视图，只在池块归还前借用。
 * @note 测试构建使用设计向量的组密钥，冲突计划撤销本轮授权，等待下一 PPS。
 */
static void accept_bench_plan(const io_rx_t *rx)
{
    const size_t window_header = 4U;
    if (!s_wired_slots.time_valid || s_plan_conflict || rx->len <= window_header ||
        rx->timestamp_us < s_wired_slots.pps_us) {
        return;
    }
    uint64_t offset = rx->timestamp_us - s_wired_slots.pps_us;
    if (offset < 650000U || offset >= 700000U) {
        return;
    }

    const business_context_t context = {
        .session = 0x1234U, .time_domain = s_wired_pps.time_domain, .round = s_wired_slots.round, .node = s_business.cfg.node};
    const uint8_t *bytes = rx->data + window_header;
    size_t length        = rx->len - window_header;
    business_plan_t plan = {0};
    if (!business_plan_parse(&context, bytes, length, &plan)) {
        return;
    }
    if (s_wired_slots.plan.valid) {
        s_plan_conflict          = s_plan_length != (uint8_t)length ||
                                   memcmp(s_plan_frame, bytes, length) != 0;
        s_wired_slots.plan.valid = !s_plan_conflict;
        return;
    }
    const downlink_plan_t request = {
        .second = context.round, .mode = (uint8_t)plan.mode, .listen_mask = plan.mask, .uploader = plan.mode == SLOT_MODE_UPLOAD ? (plan.mask == 1U ? 1U : plan.mask == 2U ? 2U
                                                                                                                                                                           : 3U)
                                                                                                                                 : 0U,
        .lease_id          = plan.lease_id,
        .upload_authorized = plan.upload_authorized,
        .valid             = true};
    if (slot_apply_downlink_plan(&s_wired_slots, &request) == OK) {
        memcpy(s_plan_frame, bytes, length);
        s_plan_length = (uint8_t)length;
    }
}
#endif

enum {
    IO_POOL_BLOCKS   = 4U,
    IO_QUEUE_DEPTH   = 4U,
    HD21E_SCAN       = 1U,
    HD21E_CONNECT_RX = 2U,
    HD21E_CONNECT_TX = 4U
};

static radio_registry_t s_registry;                             /**< 启动期无线设备表。 */
static radio_io_t s_io;                                         /**< 当前只绑定 H21E 的收发中间件。 */
static uint8_t s_tx_memory[IO_POOL_BLOCKS * RADIO_MAX_PAYLOAD]; /**< 发送池存储。 */
static uint8_t s_rx_memory[IO_POOL_BLOCKS * RADIO_MAX_PAYLOAD]; /**< 接收池存储。 */
static pool_t s_tx_pool;                                        /**< 发送块池。 */
static pool_t s_rx_pool;                                        /**< 接收块池。 */
static io_item_t s_ctrl_storage[IO_QUEUE_DEPTH];                /**< 控制发送队列。 */
static io_item_t s_data_storage[IO_QUEUE_DEPTH];                /**< 数据发送队列。 */
static io_item_t s_rx_storage[IO_QUEUE_DEPTH];                  /**< 接收队列。 */
static io_item_t s_done_storage[IO_QUEUE_DEPTH];                /**< 完成队列。 */
static message_queue_t s_ctrl_queue;                            /**< 控制发送队列对象。 */
static message_queue_t s_data_queue;                            /**< 数据发送队列对象。 */
static message_queue_t s_rx_queue;                              /**< 接收队列对象。 */
static message_queue_t s_done_queue;                            /**< 完成队列对象。 */
static bool s_radio_ready;                                      /**< 设备是否已经成功绑定。 */

/**
 * @brief 选择应答可提交的固定上行槽，未锁定时开启台架应答窗口。
 * @param[in] now_us 与 PPS 观测同源的 TIM2 微秒。
 * @param[out] due 非空期限，成功时写入；失败时保持原值。
 * @return OK 已安排；其他状态表示台架临时窗口未被驱动受理。
 * @note 锁定时只入队，实际 WAKE 和方向由时隙调度负责。
 */
static status_t plan_bench_tx(uint64_t now_us, io_due_t *due)
{
#if CONFIG_TEST_WIRED_PPS
    if (s_wired_slots.time_valid) {
        const slot_entry_t *slot = &s_wired_slots.cfg.entries[s_wired_slots.cfg.node - 1U];
        uint64_t start           = s_wired_slots.pps_us + (uint64_t)slot->open_ms * 1000U;
        uint64_t end             = s_wired_slots.pps_us + (uint64_t)slot->close_ms * 1000U;
        if (now_us + 125000U >= end) {
            start += 1000000U;
            end += 1000000U;
        }
        *due = (io_due_t){.not_before_us = start, .finish_by_us = end};
        return OK;
    }
#endif
    const io_due_t bench = {.not_before_us = now_us + 100000U, .finish_by_us = now_us + 800000U};
    status_t status      = radio_io_window(&s_io, bench.not_before_us, bench.finish_by_us,
                                           HD21E_CONNECT_RX | HD21E_CONNECT_TX);
    if (status == OK) {
        *due = bench;
    }
    return status;
}

#if CONFIG_DEBUG_SHELL
static debug_shell_t s_shell;  /**< 主循环独占的调试命令状态。 */
static priv_ledger_t s_ledger; /**< 台架 H21E 事务台账。 */
static uint32_t s_tx_token;    /**< 最近提交的台架 H21E 传输令牌。 */
static uint32_t s_tx_txn;      /**< 与最近提交令牌对应的事务号。 */

/**
 * @brief 把 Shell 文本提交到当前目标的调试串口。
 * @param[in] context 未使用。
 * @param[in] data 输出字节。
 * @param[in] length 字节数。
 * @note 仅由主循环调用。F407 通过 USART1 阻塞发送，HC32F460 通过 USART3 发送队列异步输出。
 */
static void shell_write(void *context, const uint8_t *data, size_t length)
{
    (void)context;
    (void)board_debug_write(data, length);
}

/**
 * @brief 生成 Shell 可读的采样、H21E 和无线中间件状态文本。
 * @param[in] context 未使用。
 * @param[out] out 目标缓冲。
 * @param[in] capacity 缓冲容量。
 * @note 只读采样/驱动/中间件快照，不修改状态；输出被 snprintf 截断时保留零结尾。
 */
static void shell_status(void *context, char *out, size_t capacity)
{
    (void)context;
    sampling_state_t state = {0};
    hd21e_f407_status_t rf = {0};
    io_stats_t io          = {0};
    uint64_t now_us        = 0U;
    uint64_t wrem_us       = 0U;

    sampling_get_state(&state);
    hd21e_f407_get_status(&rf);
    radio_io_get_stats(&s_io, &io);
    now_us = sampling_now_us();
    if (rf.window_requested && rf.window_end_us > now_us) {
        wrem_us = rf.window_end_us - now_us;
    }
    unsigned long second = 0UL;
    unsigned int locked  = 0U;
#if CONFIG_TEST_WIRED_PPS
    second = (unsigned long)s_wired_slots.round;
    locked = s_wired_slots.time_valid ? 1U : 0U;
#endif
    (void)snprintf(out, capacity,
                   "pps=%lu lock=%u sec=%lu fault=%lu frames=%lu epoch=%lu restarts=%lu lost=%lu radio=%s boot=%u link=%u\r\n"
                   "h21e: bootcnt=%lu linkcnt=%lu wake=%u wakecnt=%lu gen=%lu phy=%u wreq=%u wsent=%u wacc=%u wact=%u wid=%lu wtoken=%lu wflags=%02X wready=%02X wrem_us=%llu txp=%u txs=%u txtok=%lu txsrc=%u txdst=%u txses=%u txmsg=%u txlen=%u txerr=%lu rxovr=%lu proto=%lu uart=%lu evt=%u\r\n"
                   "io: gen=%lu q=%lu done=%lu exp=%lu full=%lu ovf=%lu phy=%lu herr=%lu\r\n"
                   "srv: seen=%u flags=%02X stage=%u adv=%lu/%lu/%lu last=%lu\r\n"
                   "srvw: calls=%lu acc=%lu st=%lu h=%u t=%u len=%u prop=%u desc=%u access=%u sub=%u "
                   "pair_ev=%u pair_st=%lu auth_ev=%u auth_st=%lu algo=%u bond=%u int=%u sec=%lu clr=%lu fw=%s\r\n",
                   (unsigned long)state.pps_count, locked, second, (unsigned long)state.fault_count,
                   (unsigned long)state.frames, (unsigned long)state.epoch,
                   (unsigned long)state.restarts, (unsigned long)state.capture_lost,
                   s_radio_ready ? "ready" : "offline",
                   rf.boot_seen ? 1U : 0U, rf.link_up ? 1U : 0U,
                   (unsigned long)rf.boot_count, (unsigned long)rf.link_up_count,
                   rf.wake_high ? 1U : 0U, (unsigned long)rf.wake_count,
                   (unsigned long)rf.generation, rf.phy_valid ? 1U : 0U,
                   rf.window_requested ? 1U : 0U, rf.window_sent ? 1U : 0U,
                   rf.window_accepted ? 1U : 0U, rf.window_active ? 1U : 0U,
                   (unsigned long)rf.window_id, (unsigned long)rf.window_token,
                   (unsigned int)rf.window_flags, (unsigned int)rf.window_ready,
                   (unsigned long long)wrem_us,
                   rf.tx_pending ? 1U : 0U, rf.tx_sent ? 1U : 0U,
                   (unsigned long)rf.tx_token, (unsigned int)rf.tx_source,
                   (unsigned int)rf.tx_destination, (unsigned int)rf.tx_session,
                   (unsigned int)rf.tx_message_id, (unsigned int)rf.tx_length,
                   (unsigned long)rf.tx_errors, (unsigned long)rf.rx_overruns,
                   (unsigned long)rf.protocol_errors, (unsigned long)rf.uart_length,
                   (unsigned int)rf.event_count,
                   (unsigned long)s_io.generation, (unsigned long)io.queued,
                   (unsigned long)io.completed, (unsigned long)io.expired,
                   (unsigned long)io.full, (unsigned long)io.overflows,
                   (unsigned long)io.phy_changes, (unsigned long)io.hardware_errors,
                   rf.srv_radio_seen ? 1U : 0U, (unsigned int)rf.srv_radio.flags,
                   (unsigned int)rf.srv_radio.fail_stage,
                   (unsigned long)rf.srv_radio.attempts,
                   (unsigned long)rf.srv_radio.ok, (unsigned long)rf.srv_radio.fail,
                   (unsigned long)rf.srv_radio.last_status,
                   (unsigned long)rf.srv_radio.write_calls,
                   (unsigned long)rf.srv_radio.write_accepts,
                   (unsigned long)rf.srv_radio.write_last_status,
                   (unsigned int)rf.srv_radio.write_handle,
                   (unsigned int)rf.srv_radio.write_type,
                   (unsigned int)rf.srv_radio.write_length,
                   (unsigned int)rf.srv_radio.property_handle,
                   (unsigned int)rf.srv_radio.descriptor_handle,
                   (unsigned int)rf.srv_radio.access,
                   (unsigned int)rf.srv_radio.subscribed,
                   (unsigned int)rf.srv_radio.pair_events,
                   (unsigned long)rf.srv_radio.pair_status,
                   (unsigned int)rf.srv_radio.auth_events,
                   (unsigned long)rf.srv_radio.auth_status,
                   (unsigned int)rf.srv_radio.auth_algo,
                   (unsigned int)rf.srv_radio.auth_bond,
                   (unsigned int)rf.srv_radio.auth_integrity,
                   (unsigned long)rf.srv_radio.sec_status,
                   (unsigned long)rf.srv_radio.clear_status,
                   rf.srv_radio.build_id);
}

/**
 * @brief 轮询当前目标的调试串口，将收到的单个字节交给 Shell。
 * @note F407 直接轮询 USART1。HC32F460 从 USART3 接收中断填充的队列取字节。
 */
static void shell_poll_uart(void)
{
    uint8_t byte = 0U;

    if (board_debug_read(&byte)) {
        (void)debug_shell_rx(&s_shell, byte);
    }
}

/**
 * @brief 构造一帧故障消息并安排到当前 H21E 窗口。
 * @param[in] context 未使用的 Shell 上下文。
 * @return 窗口和业务消息均已受理时返回 OK。
 * @note 使用固定节点 1 身份，仅用于链路验证；不是生产配置。
 */
static status_t shell_h21e_send(void *context)
{
    (void)context;
    if (!s_radio_ready) {
        return EAGAIN;
    }

    uint8_t body[18] = {0};
    uint8_t message[BUSINESS_MESSAGE_MAX];
    size_t message_length = 0U;
    uint64_t now_us       = sampling_now_us();
    uint32_t txn          = acq_business_next_uplink(&s_business);

    j232_write_le32(body, 1U);
    j232_write_le16(body + 4U, 2U);
    j232_write_le16(body + 14U, 1U);
    if (priv_ledger_begin_tx(&s_ledger, 0U, 0x10U, txn, now_us + 5000000U) != OK) {
        return EBUSY;
    }

    if (!business_message_encode(0x10U, txn, txn, body, (uint16_t)sizeof(body),
                                 message, sizeof(message), &message_length)) {
        (void)priv_ledger_complete(&s_ledger, 0U, txn, 1U, 0U, 0U);
        return EIO;
    }

    uint32_t token = 0U;

    io_due_t due = {0};
    if (plan_bench_tx(now_us, &due) != OK) {
        (void)priv_ledger_complete(&s_ledger, 0U, txn, 1U, 0U, 0U);
        return EBUSY;
    }

    const radio_tx_meta_t meta = {
        .session     = 0x1234U,
        .source      = acq_identity().node,
        .destination = 0U,
        .message_id  = (uint16_t)txn};

    status_t status = radio_io_tx_meta(&s_io, message, message_length,
                                       IO_CLASS_CONTROL, &due, &meta, &token);

    if (status == OK) {
        s_tx_token = token;
        s_tx_txn   = txn;
    } else {
        (void)priv_ledger_complete(&s_ledger, 0U, txn, 1U, 0U, 0U);
    }

    return status;
}

#endif

/**
 * @brief 为业务应答选择上行期限并提交控制队列。
 * @param[in] context 未使用。
 * @param[in] frame 完整消息，由中间件复制，回调返回后可复用。
 * @param[in] length 消息长度。
 * @param[in] meta 传输身份。
 * @param[in] now_us 当前 TIM2 本地单调微秒。
 * @return 窗口和发送队列受理结果。
 */
static status_t business_send(void *context, const uint8_t *frame, size_t length,
                              const radio_tx_meta_t *meta, uint64_t now_us)
{
    (void)context;
    if (!s_radio_ready) {
        return EAGAIN;
    }

    io_due_t due    = {0};
    status_t status = plan_bench_tx(now_us, &due);
    if (status != OK) {
        return status;
    }

    uint32_t token = 0U;

    return radio_io_tx_meta(&s_io, frame, length, IO_CLASS_CONTROL, &due, meta, &token);
}

/**
 * @brief 用台架节点身份初始化业务接收实例。
 * @note 当前使用节点 1。
 */
static void business_init(void)
{
    const acq_business_cfg_t cfg = {
        .node = acq_identity().node,
#if CONFIG_TEST_WIRED_PPS
        .arm_pps = arm_wired_pps
#endif
    };

    (void)acq_business_init(&s_business, &cfg, business_send, NULL);
}

/**
 * @brief 初始化 H21E 设备、收发池和四个队列。
 * @note 当前 H21E 的 radio_init 只复位并立即返回，不阻塞等待 BOOT；
 *       BOOT 由主循环中的 hd21e_step() 持续接收。
 */
static void radio_init_device(void)
{
    const io_pools_t pools   = {.tx = &s_tx_pool, .rx = &s_rx_pool};
    const io_queues_t queues = {
        .ctrl_tx    = &s_ctrl_queue,
        .data_tx    = &s_data_queue,
        .rx         = &s_rx_queue,
        .completion = &s_done_queue};

    if (pool_init(&s_tx_pool, s_tx_memory, RADIO_MAX_PAYLOAD, IO_POOL_BLOCKS) != OK ||
        pool_init(&s_rx_pool, s_rx_memory, RADIO_MAX_PAYLOAD, IO_POOL_BLOCKS) != OK ||
        message_queue_init(&s_ctrl_queue, s_ctrl_storage, sizeof(io_item_t), IO_QUEUE_DEPTH) != OK ||
        message_queue_init(&s_data_queue, s_data_storage, sizeof(io_item_t), IO_QUEUE_DEPTH) != OK ||
        message_queue_init(&s_rx_queue, s_rx_storage, sizeof(io_item_t), IO_QUEUE_DEPTH) != OK ||
        message_queue_init(&s_done_queue, s_done_storage, sizeof(io_item_t), IO_QUEUE_DEPTH) != OK ||
        radio_io_init(&s_io, &s_registry, &pools, &queues) != OK ||
        hd21e_f407_bind() != OK ||
        radio_register(&s_registry, hd21e_f407_device()) != OK) {
        return;
    }

    const radio_phy_t phy = {
        .frequency_hz  = 2400000000U,
        .bitrate_bps   = 1000000U,
        .payload_bytes = H21E_BUSINESS_MAX,
        .profile_id    = 0x2100U,
        .tx_power_dbm  = 0};
    /*
     * radio_io_select 在 H21E 首次初始化时会复位 Server，但当前实现不等 BOOT，
     * 随后返回 OK，主循环开始持续监听 USART6。s_radio_ready 为 true 只表示设备和
     * 队列已就绪，不代表 Server 已经发出 BOOT；实际 BOOT 状态看 status 的 boot=。
     * 若设备绑定/初始化本身失败，s_radio_ready 保持 false，radio_service() 不运行。
     */
    s_radio_ready = radio_io_select(&s_io, "h21e", &phy, NULL) == OK;
}

#if CONFIG_TEST_WIRED_PPS
/**
 * @brief 按配置间隔在已锁定的本机固定上行槽安排一条 STATUS。
 * @param[in] now_us 当前 TIM2 微秒，与 PPS 捕获和发送窗口共用时基。
 * @note 使用低优先级数据队列。台架未接入参数版本、健康标志和业务待办计数时，字段保留为零。
 */
static void service_periodic_status(uint64_t now_us)
{
    static uint64_t last_report_us;
#ifdef HC32F460
    const uint64_t interval = setting(CFG_INTERVAL) * 60000000ULL;
#else
    const uint64_t interval = 10000000U;
#endif
    const uint64_t next_report_us = last_report_us ? last_report_us + interval : 0U; /**< 上次入队后的下一个周期到期时刻。 */
    if (!s_wired_slots.time_valid || !hd21e_f407_link_up() || now_us < next_report_us) {
        return;
    }

    const slot_entry_t *slot = &s_wired_slots.cfg.entries[s_wired_slots.cfg.node - 1U];
    const io_due_t due       = {
        .not_before_us = s_wired_slots.pps_us + (uint64_t)slot->open_ms * 1000U,
        .finish_by_us  = s_wired_slots.pps_us + (uint64_t)slot->close_ms * 1000U};
    if (now_us < due.not_before_us || now_us - due.not_before_us > 5000U) {
        return;
    }

    uint32_t uptime            = (uint32_t)(now_us / 1000000U);
    const uint8_t body[13]     = {(uint8_t)uptime, (uint8_t)(uptime >> 8U),
                                  (uint8_t)(uptime >> 16U), (uint8_t)(uptime >> 24U), 1U};
    uint32_t sequence          = acq_business_next_uplink(&s_business);
    const radio_tx_meta_t meta = {
        .session = 0x1234U, .source = s_business.cfg.node, .destination = 0U, .message_id = (uint16_t)sequence};
    uint8_t frame[BUSINESS_MESSAGE_MAX];
    size_t length  = 0U;
    uint32_t token = 0U;

    if (business_message_encode(0x11U, sequence, sequence, body, (uint16_t)sizeof(body),
                                frame, sizeof(frame), &length) &&
        radio_io_tx_meta(&s_io, frame, length, IO_CLASS_DATA, &due, &meta, &token) == OK) {
        last_report_us = now_us;
    }
}

/**
 * @brief 在无共同时间时留出连接布防窗口，锁定后按 PPS 唤醒对应无线能力。
 * @param[in] now_us TIM2 当前单调微秒，与 slot_plan() 的结果同源。
 * @note 主循环调用；方向位按动作显式选择，预唤醒 40 ms 为台架值。
 */
static void schedule_wired_window(uint64_t now_us)
{
    if (s_io.window_active && now_us < s_io.window_close_us) {
        return;
    }
    /*
     * 链路建立前不把 Server 按业务时隙切进短窗口：
     * Server 必须保持清醒完成发现、配对、MTU、属性发现和订阅。
     * 订阅完成后 LINK_STATE 置位，再恢复普通 PPS 时隙。
     */
    if (!hd21e_f407_link_up()) {
        (void)radio_io_window(&s_io, now_us + 5000U, now_us + 900000U,
                              HD21E_CONNECT_RX | HD21E_CONNECT_TX);
        return;
    }
    if (!s_wired_slots.time_valid) {
        (void)radio_io_window(&s_io, now_us + 5000U, now_us + 900000U, HD21E_CONNECT_RX);
        return;
    }

    radio_window_t window = {0};
    if (slot_plan(&s_wired_slots, now_us, &window) != OK) return;
#if defined(HC32F460) && CONFIG_DEBUG_SHELL
    /* 工作台命令异步到达。空闲段只开连接接收，给下一计划窗保留 40 ms 预唤醒。 */
    if (window.start_us > now_us + 50000U) {
        const uint64_t round_end  = s_wired_slots.pps_us + 1000000U;
        const uint64_t listen_end = window.start_us > round_end ? round_end : window.start_us - 40000U;
        if (listen_end > now_us + 10000U) {
            (void)radio_io_window(&s_io, now_us, listen_end, HD21E_CONNECT_RX);
        }
        return;
    }
#endif
    if (window.start_us - now_us > 40000U ||
        window.start_us - s_wired_slots.pps_us >= 1000000U) {
        return;
    }
    uint32_t offset = (uint32_t)(window.start_us - s_wired_slots.pps_us);
    uint8_t mask    = 0U;
    switch (slot_action(s_wired_slots.cfg.node, true, s_wired_slots.round, offset,
                        &s_wired_slots.plan)) {
        case SLOT_UPLINK:
#ifdef HC32F460
            /* 无下行计划时，汇集端仍可在本相上行窗发起传输查询。 */
            mask = HD21E_CONNECT_TX | HD21E_CONNECT_RX;
            break;
#endif
        case SLOT_UPLOAD_TX:
            mask = HD21E_CONNECT_TX;
            break;
        case SLOT_PLAN_RX:
            mask = HD21E_SCAN | HD21E_CONNECT_RX;
            break;
        case SLOT_COMMAND_RX:
            mask = HD21E_SCAN | HD21E_CONNECT_RX;
            break;
        case SLOT_UPLOAD_ACK_RX:
            mask = HD21E_CONNECT_RX;
            break;
        default:
            return;
    }
    (void)radio_io_window(&s_io, window.start_us, window.end_us, mask);
}
#endif

#ifdef HC32F460
static transfer_t s_transfer;
static uint64_t s_announced;
static uint64_t s_transfer_until;
static uint64_t s_stream_window;
static uint32_t s_link_epoch;

#if ACQ_IDLE_WFI || defined(ACQ_POWER_MATRIX)
bool acq_app_can_sleep(void)
{
    const uint64_t now = sampling_now_us();
    return s_bench_record.state != BENCH_RECORD_PENDING && now >= s_transfer_until && !hd21e_f407_scan_draining(now);
}
#endif

#if ACQ_BENCH_BOOST
static uint64_t s_boost_until;

/** @brief 8 MHz 下先定位触发。等待 ADC2 慢窗，升频后在原环重装前完成主窗复制。 */
static void service_boost(void)
{
    bench_record_t *r = &s_bench_record;
    const uint64_t now = sampling_now_us();
    const bool high = board_hclk_mhz() == 32U;
    if (high || r->state != BENCH_RECORD_PENDING) {
        const uint32_t previous = r->consumed_fault;
        bench_record_service(r);
        if (high && previous != r->consumed_fault) s_boost_until = now + J232_IDLE_US;
    }
    if (s_transfer.maintenance) return;
    if (r->state == BENCH_RECORD_PENDING) {
        const uint64_t event_us = r->event_tick / (SAMPLING_TICK_HZ / 1000000U);
        if (high || now < event_us + 250000U) return;
        sampling_state_t state;
        sampling_get_state(&state);
        if (state.epoch != r->epoch || state.restarts != r->restart_at_trigger ||
            state.fault_count != r->consumed_fault ||
            now >= event_us + 400000U) {
            r->state = BENCH_RECORD_GAP;
            return;
        }
        if (!sampling_switch_begin(true, r->consumed_fault)) return;
        for (unsigned i = 0; i < BENCH_RECORD_FRAMES / SAMPLING_HALF_FRAMES + 1U &&
             r->state == BENCH_RECORD_PENDING; ++i) bench_record_service(r);
        if (r->state == BENCH_RECORD_PENDING || !sampling_slow_phase(r->event_tick))
            r->state = BENCH_RECORD_GAP;
        sampling_switch_end();
        s_boost_until = now + J232_IDLE_US;
        return;
    }
    const bool want = now < s_boost_until || (s_transfer.id && now < s_transfer.expiry);
    if (want != high && sampling_switch_begin(want, r->consumed_fault)) sampling_switch_end();
}
#endif

#if CONFIG_DEBUG_SHELL
/** @brief 测试触发复用故障录波路径，活动传输期间拒绝覆盖。 */
static void shell_record(bool trigger, char *out, size_t capacity)
{
    const bench_record_t *r = &s_bench_record;
    if (trigger) {
        const bool busy = r->state == BENCH_RECORD_PENDING || s_transfer.maintenance ||
                          (s_transfer.id && sampling_now_us() < s_transfer.expiry);
        const uint32_t id = sampling_test_trigger(r->consumed_fault, busy);
        if (id) (void)snprintf(out, capacity, "OK test_fault=%lu\r\n", (unsigned long)id);
        else (void)snprintf(out, capacity, "ERR capture busy or not ready\r\n");
        return;
    }
    (void)snprintf(out, capacity,
                   "record=%lu state=%lu saved=%lu aux=%u skipped=%lu tick=%llu\r\n",
                   (unsigned long)r->consumed_fault, (unsigned long)r->state, (unsigned long)r->saved,
                   sampling_aux_record(r->event_tick) ? 1U : 0U, (unsigned long)r->skipped_events,
                   (unsigned long long)r->event_tick);
}
#endif

/** @brief 替换短时隙，维持 Server 双向连接。 @param[in] now 本机单调微秒。 @return 窗口已提交或仍可用。 */
static bool hold_window(uint64_t now, bool read_received)
{
    /* 主机逐块等待应答。窗口将到期时，在请求已收齐、应答尚未提交的间隙换窗。
     * 没有新 READ 时仍在剩余 500 ms 处续窗，避免空闲连接过期。 */
#if !defined(ACQ_UART_TX_COMPARE) || defined(ACQ_RENEW_ON_READ)
    const uint32_t margin = read_received && s_transfer.id ? 1000000U : 500000U;
#else
    (void)read_received;
    const uint32_t margin = 500000U;
#endif
    if (s_stream_window > now + margin && s_io.window_active && s_io.window_close_us == s_stream_window) return true;
    s_stream_window = now + J232_IDLE_US;
    return radio_io_window(&s_io, now, s_stream_window, HD21E_CONNECT_RX | HD21E_CONNECT_TX) == OK;
}

/** @brief 主循环按需生成诊断，不操作授权、故障缓存和采样定时器。
 * @param[out] out 固定 128 字节，字段布局见 DESIGN.md。 */
static void monitor_snapshot(uint8_t *out)
{
    sampling_state_t state = {0};
    hd21e_f407_status_t rf = {0};
    uint16_t values[5] = {0};
    sampling_get_state(&state);
    hd21e_f407_get_status(&rf);
    memset(out, 0, J232_MONITOR_LEN);
    out[0] = 1U;
    out[1] = acq_identity().node;
    out[2] = rf.link_up ? 1U : 0U;
    out[3] = (uint8_t)state.restart_reason;
#if CONFIG_TEST_WIRED_PPS
    if (s_wired_slots.time_valid) out[2] |= 2U;
#endif
#if ACQ_OTA
    out[2] |= 8U;
#endif
    if (sampling_preview(values)) {
        out[2] |= 4U;
        for (uint32_t i = 0U; i < 5U; ++i) j232_write_le16(out + 52U + 2U * i, values[i]);
    }
    const uint32_t counters[] = {(uint32_t)(sampling_now_us() / 1000000U), (uint32_t)state.frames, state.epoch, state.restarts,
        state.capture_lost, state.fault_count, state.pps_count, rf.tx_errors, rf.rx_overruns, rf.protocol_errors,
        ACQ_ADC_RATE_HZ, ACQ_AUX_RATE_HZ};
    for (uint32_t i = 0U; i < sizeof(counters) / sizeof(counters[0]); ++i) j232_write_le32(out + 4U + 4U * i, counters[i]);
    memcpy(out + 64U, HRTD_J232_FW_VERSION, sizeof(HRTD_J232_FW_VERSION) - 1U);
    if (rf.srv_radio_seen) memcpy(out + 96U, rf.srv_radio.build_id, 32U);
}

/** @brief 共用故障申请与命令应答，发送池在函数返回前复制整帧。
 * @param[in] m 本轮业务。 @param[in] session 汇集会话。 @param[in] seq 非零上行序号。
 * @param[in] now 当前微秒。 @param[in] queried 是否应答下行请求。 @return 回复入队成功。 */
static bool transfer_reply(const business_message_t *m, uint16_t session, uint32_t seq, uint64_t now, bool queried)
{
    const transfer_source_t src         = {.wave = &s_bench_record, .aux = sampling_aux_record(s_bench_record.event_tick), .rate = ACQ_ADC_RATE_HZ, .monitor = monitor_snapshot,
        .slow_phase = sampling_slow_phase(s_bench_record.event_tick),
        .pending = s_bench_record.event_tick && now < s_bench_record.event_tick / (SAMPLING_TICK_HZ / 1000000U) + 250000U};
    uint8_t body[160]                   = {0};
    const uint16_t n                    = transfer_handle(&s_transfer, &src, session, now, m, body);
    if (n && body[0] == J232_OK && m->opcode == J232_CLOSE && m->length == 16U)
        sampling_release_record(s_bench_record.consumed_fault, s_bench_record.event_tick);
#if ACQ_BENCH_BOOST
    if (n && body[0] == J232_OK && m->opcode >= J232_OFFER && m->opcode <= J232_CLOSE)
        s_boost_until = now + (m->opcode == J232_CLOSE ? 1200000U : J232_IDLE_US);
#endif
    uint8_t bytes[BUSINESS_MESSAGE_MAX] = {0};
    size_t length                       = 0U;
    io_due_t due;
#if ACQ_IDLE_WFI && (ACQ_SYSCLK_MHZ == 32 || ACQ_SYSCLK_MHZ == 64)
    const bool spaced = true;
#else
    const bool spaced = false;
#endif
    const radio_tx_policy_t policy = transfer_tx_plan(m->opcode, queried, n && body[0] == J232_OK, spaced, now, &due);
    const radio_tx_meta_t meta = {.session = session, .source = acq_identity().node, .destination = 0U,
                                  .message_id = (uint16_t)seq, .policy = policy};
    uint32_t token                      = 0U;
    if (business_message_encode((uint8_t)(m->opcode | J232_RESPONSE), m->transaction, seq, body, n, bytes, sizeof(bytes), &length)) {
        return radio_io_tx_meta(&s_io, bytes, length, IO_CLASS_CONTROL, &due, &meta, &token) == OK;
    }
    return false;
}

/** @brief 录波齐全后主动申请上传，收到许可前只发送元数据。 @param[in] now 单调微秒。 */
static void request_upload(uint64_t now)
{
    static uint64_t s_retry_at  = 0U;
    if (s_transfer.id || s_bench_record.state != BENCH_RECORD_COMPLETE || now < s_retry_at ||
        s_bench_record.event_tick == s_announced || !hd21e_f407_link_up() ||
        now < s_bench_record.event_tick / (SAMPLING_TICK_HZ / 1000000U) + 250000U || !hold_window(now, false)) return;
    const uint32_t seq         = acq_business_next_uplink(&s_business);
    const business_message_t m = {.opcode = J232_OFFER, .transaction = seq, .counter = seq};
    s_retry_at                 = now + 200000U;
    if (transfer_reply(&m, 0x1234U, seq, now, false)) {
        s_announced      = s_bench_record.event_tick;
        s_transfer_until = now + J232_IDLE_US;
    }
}

/** @brief 主循环处理专用单播请求，按事务号回送一块，使用独立任务号隔离普通命令账本。
 * @param[in] rx 尚未释放的接收池对象。 @param[in] now 单调微秒。 @return 是否已消费传输消息。 */
static bool transfer_rx(const io_rx_t *rx, uint64_t now)
{
    if (rx->frame_type != H21E_DATA_RX || !rx->data || rx->len < H21E_RX_HEADER + BUSINESS_MESSAGE_HEADER) return false;
    const uint8_t *p = rx->data;
    if (!j232_transfer_request(p[H21E_RX_HEADER + 1U])) return false;
    const uint16_t session = j232_read_le16(p);
    business_message_t m   = {0};
    if (!hd21e_f407_link_up() || !session || p[2] != 0U || p[3] != acq_identity().node || j232_read_le16(p + 6) != rx->len - H21E_RX_HEADER ||
        !business_message_parse(p + H21E_RX_HEADER, rx->len - H21E_RX_HEADER, &m) || !m.transaction || !m.counter ||
        !hold_window(now, m.opcode == J232_READ)) return true;
    (void)transfer_reply(&m, session, acq_business_next_uplink(&s_business), now, true);
    s_transfer_until = s_transfer.id ? s_transfer.expiry : now + 1200000U;
    return true;
}
#endif

/**
 * @brief 消费 H21E 事件并在当前窗口释放后推进下一台架窗口。
 * @note 主循环调用。每条接收记录在交付给鉴权和业务后立即归还池块。
 */
static void radio_service(void)
{
    io_rx_t rx            = {0};
    io_tx_result_t result = {0};

    if (!s_radio_ready) {
        return;
    }

    (void)radio_io_step(&s_io, sampling_now_us(), 8U);

#ifdef HC32F460
    hd21e_f407_status_t link = {0};
    hd21e_f407_get_status(&link);
    if (!link.link_up || link.link_up_count != s_link_epoch) {
        s_transfer       = (transfer_t){0};
        s_transfer_until = 0U;
        s_link_epoch     = link.link_up_count;
    }
#endif
    while (radio_io_take_rx(&s_io, &rx) == OK) {
#ifdef HC32F460
        if (transfer_rx(&rx, sampling_now_us())) {
            (void)radio_io_release(&s_io, rx.id);
            continue;
        }
#endif
#if CONFIG_TEST_WIRED_PPS
        if (rx.frame_type == H21E_COMPACT_RX) {
            accept_bench_plan(&rx);
        }
#endif
        (void)acq_business_handle_rx(&s_business, &rx, sampling_now_us());
        (void)radio_io_release(&s_io, rx.id);
    }

    while (radio_io_take_tx_result(&s_io, &result) == OK) {
#if CONFIG_DEBUG_SHELL
        if (s_tx_token != 0U && result.token == s_tx_token) {
            (void)priv_ledger_complete(&s_ledger, 0U, s_tx_txn,
                                       result.status == OK ? 0U : 1U, 0U, 0U);
            s_tx_token = 0U;
        }
#endif
    }

#if CONFIG_DEBUG_SHELL
    priv_ledger_expire(&s_ledger, sampling_now_us());
#endif
#if CONFIG_TEST_WIRED_PPS
    uint64_t now_us = sampling_now_us();
    priv_ledger_expire(&s_business.ledger, now_us);
#ifdef HC32F460
    request_upload(now_us);
    if (now_us < s_transfer_until) {
        if (s_transfer.id) (void)hold_window(now_us, false);
        return;
    }
    if (s_stream_window != 0U) {
        s_transfer      = (transfer_t){0};
        s_stream_window = 0U;
        (void)radio_io_window(&s_io, now_us, now_us + 200000U, HD21E_CONNECT_RX);
    }
#endif
    schedule_wired_window(now_us);
    service_periodic_status(now_us);
#endif
}

/**
 * @brief 每 20 ms 反映实际采样进展、SLE 链路和 PPS 状态。
 * @note 由主循环在采样与无线服务后调用，状态灯引脚由板级定义选择。
 */
static void service_status_led(void)
{
    uint32_t now_ms = acq_board_now_ms();
    if (now_ms - s_led_update_ms < 20U) {
        return;
    }
    s_led_update_ms = now_ms;

    sampling_state_t sample = {0};
    sampling_get_state(&sample);
    const status_led_input_t input = {
        .epoch      = sample.epoch,
        .frames     = (uint32_t)sample.frames,
        .radio_link = s_radio_ready && hd21e_f407_link_up(),
#if CONFIG_TEST_WIRED_PPS
        .pps_locked = s_wired_slots.time_valid
#else
        .pps_locked = true
#endif
    };
    bool lit = status_led_step(&s_status_led, &input, now_ms);
    acq_board_led(lit);
}

/**
 * @brief 点亮启动指示并初始化采样时基、录波和无线设备。
 * @note 由板级主入口调用一次，调用前已初始化板级时钟和外设。
 */
void acq_app_init(void)
{
    s_led_update_ms = acq_board_now_ms();
    status_led_init(&s_status_led, s_led_update_ms);
    acq_board_led(true);
#ifdef HC32F460
    settings_init();
#endif
    sampling_init();
    radio_init_device();
    business_init();
#if CONFIG_TEST_WIRED_PPS
    const slot_cfg_t slots = {
        .entries         = {{50U, 200U, 1U, true}, {250U, 400U, 2U, true}, {450U, 600U, 3U, true}},
        .tx_frame_gap_ms = 50U,
        .node            = acq_identity().node};
    if (slot_init(&s_wired_slots, &slots) != OK) {
        acq_board_fatal();
    }
    /*
     * F407 自行锁相：PPS 持续输入时，捕获两条连续上升沿后置 time_valid。
     * 当前不要求秒号与 Client 一致；后续通过 UART PPS 模块注入绝对秒号。
     */
    if (arm_wired_pps(ACQ_PPS_AUTO_DOMAIN, ACQ_PPS_AUTO_FIRST_SECOND) != OK) {
        acq_board_fatal();
    }
#endif
#if CONFIG_DEBUG_SHELL
    priv_ledger_init(&s_ledger);
    s_tx_token                            = 0U;
    s_tx_txn                              = 0U;
    const debug_shell_bindings_t bindings = {
        .ctx       = NULL,
        .write     = shell_write,
#ifdef HC32F460
        .record    = shell_record,
#endif
        .status    = shell_status,
        .h21e_send = shell_h21e_send};

    (void)debug_shell_init(&s_shell, &bindings);
#endif
}

/**
 * @brief 先搬运采样，再推进 PPS、录波、无线和状态灯。
 * @note 主循环调用，PPS 纪元每个边沿只交付一次。
 */
void acq_app_step(void)
{
#if defined(ACQ_UART_TX_COMPARE)
    uart_tx_bench_step(&s_bench_record, &s_announced, s_transfer.id);
    const bool profile = (++tx_loops & 31U) == 0U;
    const uint32_t start_us = profile ? (uint32_t)sampling_now_us() : 0U;
#endif
#if ACQ_OTA
    sampling_maintenance(s_transfer.maintenance);
#endif
    sampling_service();
#if defined(ACQ_UART_TX_COMPARE)
    const uint32_t sampled_us = profile ? (uint32_t)sampling_now_us() : 0U;
#endif
#if CONFIG_TEST_WIRED_PPS
    service_wired_pps();
#endif
#if ACQ_BENCH_BOOST
    service_boost();
#else
    bench_record_service(&s_bench_record);
#endif
#ifdef HC32F460
    /* 缺口记录不可上传，仅保留死区，避免永远无法再次触发。 */
    if (s_bench_record.state == BENCH_RECORD_GAP)
        sampling_release_record(s_bench_record.consumed_fault, s_bench_record.event_tick);
#endif
#if defined(ACQ_UART_TX_COMPARE)
    const uint32_t captured_us = profile ? (uint32_t)sampling_now_us() : 0U;
#endif
    radio_service();
#if defined(ACQ_UART_TX_COMPARE)
    if (profile) {
        const uint32_t radio_us = (uint32_t)sampling_now_us() - captured_us;
        ++tx_profile[0];
        tx_profile[1] += sampled_us - start_us;
        tx_profile[2] += captured_us - sampled_us;
        tx_profile[3] += radio_us;
        if (radio_us > tx_profile[4]) tx_profile[4] = radio_us;
    }
#endif
    service_status_led();
#ifdef HC32F460
    static uint32_t s_reset_ms = 0U;
#if ACQ_OTA
    static uint32_t s_last_health;
    static uint64_t s_last_frames;
#endif
    const uint32_t ms          = acq_board_now_ms();
    if (identity_pending() || update_reset_pending()) {
        if (!s_reset_ms)
            s_reset_ms = ms;
        else if (ms - s_reset_ms >= 1000U)
            NVIC_SystemReset();
    }
#if ACQ_OTA
    else if (ms - s_last_health >= 200U) {
        sampling_state_t state = {0};
        sampling_get_state(&state);
        (void)update_health(ms, state.frames != s_last_frames && state.frames >= SAMPLING_HALF_FRAMES,
                            hd21e_f407_link_up());
        s_last_frames = state.frames;
        s_last_health = ms;
    }
#endif
#endif
#if CONFIG_DEBUG_SHELL
    shell_poll_uart();
    (void)debug_shell_step(&s_shell, 0U, 16U);
#endif
}
