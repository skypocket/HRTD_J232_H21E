/**
 * @file server_firmware.c
 * @brief HiSpark Server 角色的 GPIO 与任务接入
 * @details 把 WAKE/READY/扫描/链路回调注入 hd21e_server 状态机，UART 字节从
 *          公共任务泵入。所有协议和窗口逻辑由 hd21e_server 与 server_radio 串行执行。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版，从旧窗口适配迁移到设计公开 API。
 */
#include "hd21e_server.h"
#include "server_radio.h"
#include "h21e_fw_events.h"
#include "h21e_fw_role.h"
#include "h21e_fw_uart.h"

#include "gpio.h"
#include "los_event.h"
#include "los_tick.h"
#include "pinctrl.h"
#include "pm_dev.h"
#include "pm_pmu.h"
#include "pm_veto.h"
#include "soc_osal.h"
#include "tcxo.h"
#include "ulp_gpio.h"
#include "uart.h"

enum {
    WAKE_PIN              = 25U,
    READY_PIN             = 26U,
    WAKE_ULP_CHANNEL      = 0U,
    SERVER_WORK_EVENT     = 1U,
    SERVER_ACTIVE_WAIT_MS = 1U,
    SERVER_UART_DRAIN_US  = 1000U,
    SERVER_IDLE_CHECK_MS  = 24U,
    SRV_STEP_BUDGET       = 4U
};

/** @brief 回调共享的运行时状态，由唯一角色任务读写。 */
typedef struct {
    hd21e_server_t *server; /**< 被测/运行中的 Server 对象。 */
    uint64_t scan_until_us; /**< 被动扫描许可截止时刻，零表示未请求。 */
} firmware_platform_t;

static hd21e_server_t s_server;        /**< 采集侧唯一角色状态。 */
static firmware_platform_t s_platform; /**< 平台回调上下文。 */
static EVENT_CB_S s_work_event;        /**< 收发、链路及 WAKE 共同唤醒的 LiteOS 事件。 */
static volatile bool s_power_ready;    /**< 唤醒源和深睡回调均已安装时才允许撤销否决票。 */
static volatile bool s_uart_rearm;     /**< 深睡准备回调置位，任务恢复 UART 后清零。 */
static uint64_t s_boot_due_us;
static bool s_identity_reported;
static uint64_t s_sleep_earliest_us;   /**< READY 下降后留给 UART IDLE 回调交付尾部的截止点。 */

#if defined(CONFIG_HRTD_J232_SERVER_PERIODIC_DIAG)
enum {
    RADIO_INFO_PERIOD_US = 1000000U
};
static uint64_t s_radio_info_due_us; /**< 下一次广播诊断上报时刻。 */
static bool s_scan_diag_pending;     /**< 广播状态上报后待发送的扫描计数快照。 */
#endif

/**
 * @brief 取当前可提交的 SSAP 连接能力。
 * @param[in] context 未使用的平台上下文。
 * @param[in] now_us 当前本地时间。
 * @return 连接发送能力；未配对或未订阅时 sender 为空。
 */
static h21e_server_tx_t platform_link(void *context, uint32_t now_us)
{
    (void)context;
    return server_radio_tx(now_us);
}

/**
 * @brief 计算当前扫描/接收/发送能力并推动 SDK 扫描状态。
 * @param[in] context firmware_platform_t。
 * @return 当前能力位图。
 * @note 在窗口扫描方向有效或显式 scan 截止未到时请求扫描；过期后自动撤销请求，
 *       避免 MCU 忘记停止扫描时持续耗电。
 */
static uint8_t platform_available(void *context)
{
    firmware_platform_t *platform = context;
    hd21e_server_t *server        = platform->server;
    uint32_t now_us               = (uint32_t)uapi_tcxo_get_us();
    bool window_scan              = server->core.active &&
                                    (server->core.directions & SERVER_SCAN) != 0U &&
                                    (int32_t)(server->core.opened - now_us) <= 0 &&
                                    (int32_t)(server->core.closed - now_us) > 0;
    bool forced                   = platform->scan_until_us != 0U &&
                                    (int32_t)((uint32_t)platform->scan_until_us - now_us) > 0;
    uint8_t available             = server_radio_update(server->core.awake, window_scan || forced);

    if (!forced) {
        platform->scan_until_us = 0U;
    }

    return available;
}

/**
 * @brief 请求或撤销有界被动扫描。
 * @param[in] context firmware_platform_t。
 * @param[in] enable true 开启，false 停止。
 * @param[in] deadline_us 本次扫描许可的最晚时刻。
 * @return 已记录请求时为 true。
 */
static bool platform_scan(void *context, bool enable, uint64_t deadline_us)
{
    firmware_platform_t *platform = context;

    platform->scan_until_us = enable ? deadline_us : 0U;
    return true;
}

/**
 * @brief 读取 WAKE 引脚。
 * @param[in] context 未使用。
 * @return WAKE 为高时 true。
 */
static bool platform_wake(void *context)
{
    (void)context;
    return uapi_gpio_get_val(WAKE_PIN) == GPIO_LEVEL_HIGH;
}

/**
 * @brief 驱动 READY 引脚。
 * @param[in] context 未使用。
 * @param[in] ready 目标电平。
 * @note READY 拉低后为 UART IDLE 回调留出尾部交付时间。
 */
static void platform_set_ready(void *context, bool ready)
{
    (void)context;
    (void)uapi_gpio_set_val(READY_PIN, ready ? GPIO_LEVEL_HIGH : GPIO_LEVEL_LOW);
    if (!ready) {
        s_sleep_earliest_us = uapi_tcxo_get_us() + SERVER_UART_DRAIN_US;
    }
}

/**
 * @brief 通知任务已有新输入可处理。
 * @note 在队列写入或状态发布后调用。电源初始化失败时任务使用原有轮询。
 */
void h21e_fw_server_notify(void)
{
    if (s_power_ready) {
        (void)LOS_EventWrite(&s_work_event, SERVER_WORK_EVENT);
    }
}

/**
 * @brief 在 GPIO25 的 ULP 上升沿中断中记录 WAKE 并投递任务事件。
 * @param[in] channel ULP 通道号，由板级唤醒配置指定。
 * @note GPIO 状态机、UART 恢复和 READY 驱动均由任务完成。
 */
static void platform_wake_irq(uint8_t channel)
{
    (void)channel;
    hd21e_server_on_wake_isr(&s_server, true);
    h21e_fw_server_notify();
}

/**
 * @brief 深睡前标记 UART 需要恢复。
 * @param[in] arg SDK 设备回调参数，本回调不使用。
 * @return Server 使用 FIFO 中断接收，无 RX DMA 通道需要释放。
 */
static errcode_t platform_mark_uart_rearm(uintptr_t arg)
{
    (void)arg;
    s_uart_rearm = true;
    return ERRCODE_SUCC;
}

/**
 * @brief 为 Server 注册 ULP 唤醒通道和 SDK 深睡准备通知。
 * @note 任一步失败均保留 SDK 初始 MCU 否决票，业务仍以原有轮询运行。
 */
static void platform_power_start(void)
{
    pm_dev_ops_t ops = {.suspend = platform_mark_uart_rearm};
    if (LOS_EventInit(&s_work_event) != LOS_OK ||
        uapi_pm_register_dev_ops(PM_DEV_NONE, &ops) != ERRCODE_SUCC) {
        return;
    }

    ulp_gpio_int_wkup_cfg_t wake = {
        .ulp_gpio   = WAKE_ULP_CHANNEL,
        .wk_mux     = WAKE_PIN,
        .int_enable = true,
        .trigger    = ULP_GPIO_INTERRUPT_RISING_EDGE,
        .irq_cb     = platform_wake_irq};
    ulp_gpio_init();
    ulp_gpio_int_wkup_config(&wake, 1U);
    s_power_ready = true;
}

/**
 * @brief 在拉高 READY 前恢复 UART 接收回调和发送配置。
 * @return 成功恢复或无需恢复时为 true。
 */
bool h21e_fw_server_restore_io(void)
{
    if (!s_uart_rearm) {
        return true;
    }
    if (!h21e_fw_uart_start()) {
        return false;
    }

    hd21e_server_uart_gap(&s_server);
    s_uart_rearm = false;
    return true;
}

/**
 * @brief 空闲检查通过后撤销应用否决票，让 LiteOS 空闲钩子执行芯片睡眠。
 * @param[in] pump_empty 公共 UART 泵无待提交报告及未交付的接收批次。
 * @note 最后一次 WAKE 及 UART 检查与撤票在同一临界区。解除锁后，新事件
 *       由 LiteOS 保留至消费。超时复查确保 WAKE 已拉高时仍可恢复任务。
 */
void h21e_fw_server_wait(bool pump_empty)
{
    if (!s_power_ready) {
        (void)osal_msleep(SERVER_ACTIVE_WAIT_MS);
        return;
    }

    bool idle = false;
#if !defined(CONFIG_HRTD_J232_SERVER_PERIODIC_DIAG)
    uint64_t now_us = uapi_tcxo_get_us();
    if (pump_empty && now_us >= s_sleep_earliest_us &&
        server_radio_can_sleep() && h21e_fw_uart_can_sleep() &&
        hd21e_server_try_sleep(&s_server, now_us) == OK) {
        unsigned int saved = osal_irq_lock();
        if (!platform_wake(NULL) && !s_server.wake_event &&
            h21e_fw_event_is_empty() && h21e_fw_uart_can_sleep()) {
            idle = uapi_pm_remove_sleep_veto(PM_VETO_ID_MCU) == ERRCODE_SUCC;
        }
        osal_irq_restore(saved);
    }
#else
    (void)pump_empty;
#endif
    uint32_t wait_ms = idle ? SERVER_IDLE_CHECK_MS : SERVER_ACTIVE_WAIT_MS;
    (void)LOS_EventRead(&s_work_event, SERVER_WORK_EVENT,
                        LOS_WAITMODE_OR | LOS_WAITMODE_CLR, LOS_MS2Tick(wait_ms));
    if (idle) {
        (void)uapi_pm_add_sleep_veto(PM_VETO_ID_MCU);
    }
}

/**
 * @brief 让公共 SDK 事件泵推进连接和窗口事件。
 * @param[in] context 未使用。
 * @param[in,out] core Server 窗口/重组状态。
 * @param[out] report 产生异步上报时写入。
 * @return 是否产生一条上报。
 */
static bool platform_radio_step(void *context, h21e_server_t *core, h21e_record_t *report)
{
    (void)context;
    return server_radio_step(core, report);
}

/**
 * @brief 配置底板 GPIO、初始化 Server API 并启动 SDK 角色。
 * @return 初始化全部成功时为 true。
 * @note READY 先拉低再切输出，避免上电瞬间误报 UART 可交互。
 *       仅台架诊断构建安排周期状态上报。
 */
bool h21e_fw_role_start(void)
{
    uapi_gpio_init();
    if (uapi_pin_set_mode(WAKE_PIN, PIN_MODE_0) != ERRCODE_SUCC ||
        uapi_pin_set_pull(WAKE_PIN, PIN_PULL_DOWN) != ERRCODE_SUCC ||
        uapi_gpio_set_dir(WAKE_PIN, GPIO_DIRECTION_INPUT) != ERRCODE_SUCC ||
        uapi_pin_set_mode(READY_PIN, PIN_MODE_0) != ERRCODE_SUCC ||
        uapi_gpio_set_val(READY_PIN, GPIO_LEVEL_LOW) != ERRCODE_SUCC ||
        uapi_gpio_set_dir(READY_PIN, GPIO_DIRECTION_OUTPUT) != ERRCODE_SUCC) {
        return false;
    }

    /* GPIO21（模组 3 脚、底板 J2-4）由 PMU 选择为低有效 NRST。
     * SDK 同时设置复用、上拉和输入使能。等待期间保持 READY 为低。 */
    if (uapi_pmu_control(PMU_CONTROL_PIN_RESET_ENABLE, (uint8_t)S_MGPIO21) != ERRCODE_SUCC) {
        return false;
    }

    s_platform.server            = &s_server;
    s_platform.scan_until_us     = 0U;
    const hd21e_server_cfg_t cfg = {
        .ctx        = &s_platform,
        .link       = platform_link,
        .available  = platform_available,
        .wake_level = platform_wake,
        .set_ready  = platform_set_ready,
        .scan       = platform_scan,
        .radio_step = platform_radio_step};

    if (hd21e_server_init(&s_server, &cfg) != OK ||
        hd21e_server_start(&s_server) != OK) {
        return false;
    }

    s_boot_due_us = uapi_tcxo_get_us() + 500000U;
    platform_power_start();
#if defined(CONFIG_HRTD_J232_SERVER_PERIODIC_DIAG)
    s_radio_info_due_us = uapi_tcxo_get_us() + RADIO_INFO_PERIOD_US;
#endif
    return true;
}

/**
 * @brief 丢弃 UART 缺口之前的半帧，保留窗口和连接状态。
 */
void h21e_fw_role_gap(void)
{
    hd21e_server_uart_gap(&s_server);
}

/**
 * @brief 向 Server 解析器喂入一个 UART 字节并取出一条上报。
 * @param[in] byte 当前 UART 字节。
 * @param[in] now_us 完整记录校验时的本地时间。
 * @param[out] report 取到的上报，可能来自更早的命令或当前字节。
 * @return 是否生成待发送上报。
 * @note 即使当前字节只是半帧，也会先尝试取走先前排队的异步上报。
 */
bool h21e_fw_role_byte(uint8_t byte, uint32_t now_us, h21e_record_t *report)
{
    (void)hd21e_server_feed_uart(&s_server, byte, now_us);

    return hd21e_server_take_report(&s_server, report) == OK;
}

/**
 * @brief Server 角色始终使用 H21E 二进制 UART 协议。
 * @return 总是 true。
 */
bool h21e_fw_role_use_binary(void)
{
    return true;
}

/**
 * @brief 推进 Server 状态机，提取已排队的业务、窗口和链路记录。
 * @param[in] now_us 当前本地时间。
 * @param[out] report 可空；空时保留报告队列且不拉取新事件。
 * @return 是否生成上报。
 * @note 启用台架诊断时，业务报告队列为空后才尝试发送周期射频诊断。
 */
bool h21e_fw_role_poll(uint32_t now_us, h21e_record_t *report)
{
    if (report == NULL) {
        return false;
    }
    (void)hd21e_server_step(&s_server, now_us, SRV_STEP_BUDGET);

    if (hd21e_server_take_report(&s_server, report) == OK) {
        return true;
    }

    /* 无线尚未初始化时，允许 MCU 在 BOOT 丢失后重新握手。 */
    if (!s_server.core.identity.node) {
        uint64_t now = uapi_tcxo_get_us();
        if (!s_server.core.awake || now < s_boot_due_us) return false;
        s_boot_due_us = now + 500000U;
        h21e_make_boot(report);
        return true;
    }
    if (!s_identity_reported && s_server.core.awake) {
        h21e_radio_info_t info = {0};
        server_radio_get_info(&info);
        h21e_make_radio_info(report, &info);
        s_identity_reported = true;
        return true;
    }

#if defined(CONFIG_HRTD_J232_SERVER_PERIODIC_DIAG)
    if (s_scan_diag_pending) {
        server_radio_make_scan_diag(report);
        s_scan_diag_pending = false;
        return true;
    }

    uint64_t current = uapi_tcxo_get_us();
    if (current >= s_radio_info_due_us) {
        h21e_radio_info_t info = {0};

        server_radio_get_info(&info);
        h21e_make_radio_info(report, &info);
        s_scan_diag_pending = true;
        s_radio_info_due_us = current + RADIO_INFO_PERIOD_US;
        return true;
    }
#endif
    return false;
}
