/**
 * @file h21e_fw_main.c
 * @brief HiSpark H21E 应用入口及 UART 调度
 * @details LiteOS 任务以角色接口驱动 Client 或 Server，DMA 中断保留短路径。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "h21e_fw_role.h"
#include "h21e_fw_uart.h"

#include "app_init.h"
#include "soc_osal.h"
#include "tcxo.h"

enum {
    FW_STACK     = 4096U,
    FW_PRIORITY  = 27U,
    RX_BATCH     = 96U,
    POLL_WAIT_MS = 1U
};

typedef struct {
    h21e_record_t report;    /**< 尚未被 DMA 接受的报告必须完整保留。 */
    uint8_t bytes[RX_BATCH]; /**< 取到但暂未全部交给角色解析器的批次。 */
    size_t used;             /**< 批次中可读字节数。 */
    size_t offset;           /**< 下一个待解析字节。 */
    bool pending;            /**< 当前报告仍待提交。 */
} firmware_pump_t;

/**
 * @brief 推进角色状态和 UART 批次，报告背压时仍允许角色结束限时广播。
 * @param[in,out] pump 非空，单任务独占 UART 报告和接收游标。
 */
static void pump_uart(firmware_pump_t *pump)
{
    if (pump->pending) {
        if (!h21e_fw_uart_send(&pump->report)) {
            (void)h21e_fw_role_poll((uint32_t)uapi_tcxo_get_us(), NULL);
            return;
        }

        pump->pending = false;
    }

    uint32_t now = (uint32_t)uapi_tcxo_get_us();

    if (h21e_fw_role_poll(now, &pump->report)) {
        pump->pending = true;
        return;
    }

    if (pump->offset == pump->used) {
        bool gap = false;

        pump->used   = h21e_fw_uart_take(pump->bytes, sizeof(pump->bytes), &gap);
        pump->offset = 0U;
        if (gap) {
            h21e_fw_role_gap();
        }
    }

    while (pump->offset < pump->used) {
        now = (uint32_t)uapi_tcxo_get_us();
        if (h21e_fw_role_byte(pump->bytes[pump->offset], now, &pump->report)) {
            ++pump->offset;
            pump->pending = true;
            break;
        }

        ++pump->offset;
    }
}

/**
 * @brief 连续驱动固定批次调度，并在硬件初始化后发出上电版本。
 * @param[in] argument LiteOS 任务参数，本应用未使用。
 * @return 初始化失败时退出任务，正常时持续运行。
 */
static int run_firmware(void *argument)
{
    static firmware_pump_t s_pump; /**< 固定内存由唯一固件任务使用。 */

    (void)argument;
    if (!h21e_fw_uart_start() || !h21e_fw_role_start()) {
        return -1;
    }

    if (h21e_fw_role_use_binary()) {
        h21e_make_boot(&s_pump.report);
        s_pump.pending = true;
    }

    for (;;) {
#if defined(CONFIG_HRTD_J232_ROLE_SERVER)
        if (!h21e_fw_server_restore_io()) {
            (void)osal_msleep(POLL_WAIT_MS);
            continue;
        }
#endif
        pump_uart(&s_pump);
#if defined(CONFIG_HRTD_J232_ROLE_SERVER)
        h21e_fw_server_wait(!s_pump.pending && s_pump.offset == s_pump.used);
#else
        (void)osal_msleep(POLL_WAIT_MS);
#endif
    }
}

/** @brief SDK 应用初始化阶段创建单个角色任务，所有协议状态在该任务串行更新。 */
static void start_firmware(void)
{
    osal_task *task = osal_kthread_create(run_firmware, NULL, "HRTD-J232-H21E", FW_STACK);

    if (task != NULL) {
        (void)osal_kthread_set_priority(task, FW_PRIORITY);
    }
}

app_run(start_firmware);
