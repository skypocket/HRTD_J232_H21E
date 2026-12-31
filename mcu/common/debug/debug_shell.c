/**
 * @file debug_shell.c
 * @brief F407 台架调试命令行实现
 * @details 命令行按换行结束，支持 CRLF 和 LF。输入被放入固定环形缓存，主循环
 *          每个 step 最多消费给定字节数，避免串口连续输入长期占用采样循环。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "debug_shell.h"
#include "hrtd_j232_version.h"
#if defined(HC32F460)
#include "sampling.h"
#include "hd21e_f407.h"
#include "main.h"
#endif

#include <stdio.h>
#include <string.h>

/** @brief 单条命令处理函数。 */
typedef void (*debug_shell_handler_t)(debug_shell_t *shell, const char *args);

/** @brief 命令表项。 */
typedef struct {
    const char *name;              /**< 命令名，不含空格。 */
    const char *usage;             /**< 帮助文本。 */
    debug_shell_handler_t handler; /**< 执行函数。 */
} debug_shell_command_t;

/**
 * @brief 向输出设备写入一段文本。
 * @param[in] shell Shell 对象。
 * @param[in] text 以零结尾的文本。
 * @note 输出回调为空时安全跳过。
 */
static void shell_write(debug_shell_t *shell, const char *text)
{
    if (shell->bindings.write != NULL) {
        shell->bindings.write(shell->bindings.ctx, (const uint8_t *)text, strlen(text));
    }
}

/**
 * @brief 输出命令表的帮助文本。
 * @param[in] shell Shell 对象。
 * @param[in] args 未使用。
 */
static void command_help(debug_shell_t *shell, const char *args);

/**
 * @brief 输出当前状态快照。
 * @param[in] shell Shell 对象。
 * @param[in] args 未使用。
 */
static void command_status(debug_shell_t *shell, const char *args)
{
    (void)args;
    if (shell->bindings.status == NULL) {
        shell_write(shell, "ERR status unavailable\r\n");
        return;
    }

    static char s_buffer[1024];

    shell->bindings.status(shell->bindings.ctx, s_buffer, sizeof(s_buffer));
    shell_write(shell, s_buffer);
}

#if defined(HC32F460)
/** @brief 只允许显式的 record trigger 产生测试录波。 */
static void command_record(debug_shell_t *shell, const char *args)
{
    char text[192];
    if (!shell->bindings.record || (*args && strcmp(args, "trigger") != 0)) {
        shell_write(shell, "ERR usage: record [trigger]\r\n");
        return;
    }
    shell->bindings.record(*args != 0, text, sizeof(text));
    shell_write(shell, text);
}

/** @brief 最近一次补发与对应回执均从首发起算，未收到匹配回执时 receipt_us 为零。 */
static void command_rfretry(debug_shell_t *shell, const char *args)
{
    (void)args;
    const hd21e_diag_t d = hd21e_f407_diag();
    char text[256];
    (void)snprintf(text, sizeof(text),
                   "rf rechecks=%lu hits=%lu late=%lu duplicate=%lu retry_token=%lu "
                   "retry_us=%lu receipt_us=%lu miss_token=%lu\r\n",
                   (unsigned long)d.rechecks, (unsigned long)d.recheck_hits,
                   (unsigned long)d.late_result, (unsigned long)d.duplicate_result,
                   (unsigned long)d.retry_token, (unsigned long)d.retry_elapsed_us,
                   (unsigned long)d.receipt_elapsed_us, (unsigned long)d.miss_token);
    shell_write(shell, text);
}

/** @brief 查询协议丢弃与回执统计，不复位计数器。 */
static void command_rfdiag(debug_shell_t *shell, const char *args)
{
    (void)args;
    const hd21e_diag_t d = hd21e_f407_diag();
    char text[768];
    (void)snprintf(text, sizeof(text),
                   "rf boot=%lu win=%lu info=%lu compact=%lu oversize=%lu unknown=%lu identity=%lu "
                   "type=%lu len=%lu value=%lu sent=%lu match=%lu stray=%lu peak_us=%lu read_miss=%lu "
                   "other_miss=%lu miss_len=%lu token=%lu margin_us=%lu changed=%lu discarded=%lu "
                   "scan_ok=%lu short=%lu late=%lu old=%lu unready=%lu early=%lu lag_us=%lu reads=%lu other=%lu op=%lu retry=%lu offer_retry=%lu "
                   "notices=%lu notice_miss=%lu query_miss=%lu notice_retry=%lu\r\n",
                   (unsigned long)d.boot, (unsigned long)d.window, (unsigned long)d.info,
                   (unsigned long)d.compact, (unsigned long)d.oversize, (unsigned long)d.unknown,
                   (unsigned long)d.identity, (unsigned long)d.last_type, (unsigned long)d.last_length,
                   (unsigned long)d.last_value, (unsigned long)(d.first_read + d.first_other), (unsigned long)d.matched,
                   (unsigned long)d.stray, (unsigned long)d.peak_us, (unsigned long)d.read_miss,
                   (unsigned long)d.other_miss, (unsigned long)d.miss_length, (unsigned long)d.miss_token,
                   (unsigned long)d.miss_margin, (unsigned long)d.miss_changed, (unsigned long)d.discarded,
                   (unsigned long)d.scan_ok, (unsigned long)d.scan_short, (unsigned long)d.scan_late, (unsigned long)d.scan_changed,
                   (unsigned long)d.scan_not_ready, (unsigned long)d.scan_early, (unsigned long)d.scan_max_us,
                   (unsigned long)d.first_read, (unsigned long)d.first_other, (unsigned long)d.miss_opcode,
                   (unsigned long)d.send_retries, (unsigned long)d.offer_retries,
                   (unsigned long)d.notices, (unsigned long)d.notice_miss, (unsigned long)d.query_miss, (unsigned long)d.notice_retries);
    shell_write(shell, text);
}

/**
 * @brief 输出原始 PPS 间隔及最近的 ADC 重启信息，供短报文台架采样。
 * @param[in,out] shell 主循环持有的非空调试会话，输出写入其串口。
 * @param[in] args 本命令不读取参数，可为空。
 */
static void command_timing(debug_shell_t *shell, const char *args)
{
    (void)args;
    static const char *const s_reasons[] = {
        [SAMPLING_RESTART_NONE]         = "none",
        [SAMPLING_RESTART_ARM]          = "arm",
        [SAMPLING_RESTART_STALL]        = "stall",
        [SAMPLING_RESTART_POLL_GAP]     = "poll_gap",
        [SAMPLING_RESTART_BACKLOG]      = "backlog",
        [SAMPLING_RESTART_DMA]          = "dma",
        [SAMPLING_RESTART_COUNTER]      = "frame_counter",
        [SAMPLING_RESTART_COPY_OVERLAP] = "copy_overlap",
        [SAMPLING_RESTART_CLOCK]        = "clock"};
    sampling_state_t state = {0};
    const board_uart_stats_t uart = board_uart_stats();
    hd21e_f407_status_t rf;
    hd21e_f407_get_status(&rf);
    char text[576];
    sampling_get_state(&state);
    (void)snprintf(text, sizeof(text),
                   "pps=%lu period_ticks=%llu rejected=%lu frames=%llu epoch=%lu restarts=%lu reason=%s gap_us=%lu clock=%s hclk_mhz=%u uart_max_us=%lu uart_late=%lu uart_err=%lu tx_abort=%lu unread=%lu suppressed=%lu dead_ms=%lu tx_retry=%lu tx_miss=%lu tx_wait=%lu tx_reject=%lu tx_partial=%lu dma_flags=%lu dma_pos=%lu dma_left=%lu dma_src=%lu adc_hz=%lu\r\n",
                   (unsigned long)state.pps_count, (unsigned long long)state.pps_period_ticks,
                   (unsigned long)state.pps_rejected, (unsigned long long)state.frames,
                   (unsigned long)state.epoch, (unsigned long)state.restarts,
                   s_reasons[state.restart_reason], (unsigned long)state.restart_gap_us,
#if defined(ACQ_POWER_MATRIX)
                   board_clock_xtal_ready() ? "XTAL8_PLL" : "HRC_PLL", board_hclk_mhz(),
#else
                   board_clock_xtal_ready() ? "XTAL8_PLL" : "UNVERIFIED", board_hclk_mhz(),
#endif
                   (unsigned long)uart.max_gap_us, (unsigned long)uart.late, (unsigned long)uart.errors, (unsigned long)uart.tx_aborted,
                   (unsigned long)state.unread, (unsigned long)state.suppressed, (unsigned long)state.dead_ms,
                   (unsigned long)rf.tx_retries, (unsigned long)rf.tx_no_result, (unsigned long)rf.tx_not_sent,
                   (unsigned long)rf.tx_rejected, (unsigned long)rf.tx_partial,
                   (unsigned long)state.dma_flags, (unsigned long)state.dma_position, (unsigned long)state.dma_left,
                   (unsigned long)state.dma_error, (unsigned long)ACQ_ADC_RATE_HZ);
#if ACQ_BENCH_BOOST
    const size_t n = strlen(text);
    if (n >= 2U) (void)snprintf(text + n - 2U, sizeof(text) - n + 2U, " switches=%lu\r\n", (unsigned long)sampling_switch_count());
#endif
    shell_write(shell, text);
}
#endif

/**
 * @brief 输出构建和协议版本。
 * @param[in] shell Shell 对象。
 * @param[in] args 未使用。
 */
static void command_version(debug_shell_t *shell, const char *args)
{
    (void)args;
#if defined(HC32F460)
    shell_write(shell, "HRTD-J232-F460 " HRTD_J232_FW_VERSION " protocol 1 schema 1\r\n");
#else
    shell_write(shell, "HRTD-J232-F407 " HRTD_J232_FW_VERSION " protocol 1 schema 1\r\n");
#endif
}

/**
 * @brief 报告当前台架构建未接入的可选服务。
 * @param[in] shell Shell 对象。
 * @param[in] args 未使用。
 */
static void command_unavailable(debug_shell_t *shell, const char *args)
{
    (void)args;
    shell_write(shell, "ERR EUNSUP: service not built in H21E validation target\r\n");
}

/**
 * @brief 触发布局好的 H21E 台架测试帧。
 * @param[in] shell Shell 对象。
 * @param[in] args 未使用。
 */
static void command_h21e(debug_shell_t *shell, const char *args)
{
    (void)args;
    if (shell->bindings.h21e_send == NULL) {
        shell_write(shell, "ERR EUNSUP: H21E bench send not bound\r\n");
        return;
    }

    status_t status = shell->bindings.h21e_send(shell->bindings.ctx);
    char text[48];

    (void)snprintf(text, sizeof(text), "h21e send: status=%d\r\n", (int)status);
    shell_write(shell, text);
}

/**
 * @brief 输出命令帮助。
 * @param[in] shell Shell 对象。
 * @param[in] args 未使用。
 */
static void command_help(debug_shell_t *shell, const char *args)
{
    (void)args;
    shell_write(shell, "Commands:\r\n"
                       "  help                 show this help\r\n"
                       "  status               sampling and radio status\r\n"
#if defined(HC32F460)
                       "  record [trigger]     status or software trigger (replaces RAM record)\r\n"
                       "  rfdiag               radio receive and receipt counters\r\n"
                       "  rfretry              retry and receipt timing\r\n"
                       "  timing               PPS interval and ADC restart reason\r\n"
#endif
                       "  version              build and protocol version\r\n"
                       "  rf list              radio profiles (not built)\r\n"
                       "  param list|get|set   parameter service (not built)\r\n"
                       "  RFTEST LIST|STATUS   power test (not built)\r\n");
}

/** @brief 命令表，保持静态只读，不动态注册。 */
static const debug_shell_command_t s_commands[] = {
    {"help", "show help", command_help},
    {"status", "show system status", command_status},
#if defined(HC32F460)
    {"record", "show or trigger bench record", command_record},
    {"rfdiag", "show radio counters", command_rfdiag},
    {"rfretry", "show retry counters", command_rfretry},
    {"timing", "show PPS and ADC timing", command_timing},
#endif
    {"version", "show version", command_version},
    {"rf", "radio operations", command_unavailable},
    {"param", "parameter operations", command_unavailable},
    {"h21e", "queue H21E bench message", command_h21e},
    {"RFTEST", "radio power test", command_unavailable}};

/**
 * @brief 按命令名查找表项。
 * @param[in] name 命令名。
 * @return 命令表项，未知命令返回 NULL。
 */
static const debug_shell_command_t *find_command(const char *name)
{
    for (size_t i = 0U; i < sizeof(s_commands) / sizeof(s_commands[0]); ++i) {
        if (strcmp(s_commands[i].name, name) == 0) {
            return &s_commands[i];
        }
    }

    return NULL;
}

/**
 * @brief 执行一行已闭合的命令。
 * @param[in,out] shell Shell 对象。
 * @param[in] line 以零结尾的命令行。
 * @note 命令名后的参数原样传入处理器；空行忽略。
 */
static void execute_line(debug_shell_t *shell, char *line)
{
    while (*line == ' ' || *line == '\t') {
        ++line;
    }

    if (*line == '\0') {
        return;
    }

    char *name = line;
    char *args = line;

    while (*args != '\0' && *args != ' ' && *args != '\t') {
        ++args;
    }

    if (*args != '\0') {
        *args = '\0';
        ++args;
    }

    const debug_shell_command_t *command = find_command(name);

    if (command == NULL) {
        ++shell->invalid;
        shell_write(shell, "ERR EINVAL: unknown command\r\n");
        return;
    }

    ++shell->commands;
    command->handler(shell, args);
}

/**
 * @brief 将回调配置按值保存到 Shell，避免继续访问调用方的临时变量。
 * @param[out] shell 非空实例，成功时清空输入缓冲及计数。
 * @param[in] bindings 非空回调表，借用至返回；其中 ctx 仍由调用者持有。
 * @return OK 初始化完成；EINVAL 表或写回调缺失，实例保持原值。
 */
status_t debug_shell_init(debug_shell_t *shell, const debug_shell_bindings_t *bindings)
{
    if (shell == NULL || bindings == NULL || bindings->write == NULL) {
        return EINVAL;
    }

    memset(shell, 0, sizeof(*shell));
    shell->bindings = *bindings;
    return OK;
}

/**
 * @brief 向输入环投入一个字节。
 * @param[in,out] shell 对象。
 * @param[in] byte 输入字节。
 * @return OK、EBUSY 或 EINVAL。
 */
status_t debug_shell_rx(debug_shell_t *shell, uint8_t byte)
{
    if (shell == NULL) {
        return EINVAL;
    }

    if (shell->rx_used == DEBUG_SHELL_RX_DEPTH) {
        ++shell->overflows;
        return EBUSY;
    }

    uint16_t tail = (uint16_t)((shell->rx_head + shell->rx_used) % DEBUG_SHELL_RX_DEPTH);

    shell->rx[tail] = byte;
    ++shell->rx_used;
    return OK;
}

/**
 * @brief 解析输入并按预算执行完整行。
 * @param[in,out] shell 对象。
 * @param[in] now_us 当前时间，预留给异步命令。
 * @param[in] budget 最多消费字节数。
 * @return 下一次期限。
 */
uint64_t debug_shell_step(debug_shell_t *shell, uint64_t now_us, unsigned budget)
{
    (void)now_us;
    if (shell == NULL || budget == 0U) {
        return UINT64_MAX;
    }

    for (unsigned int i = 0U; i < budget && shell->rx_used != 0U; ++i) {
        uint8_t byte = shell->rx[shell->rx_head];

        shell->rx_head = (uint16_t)((shell->rx_head + 1U) % DEBUG_SHELL_RX_DEPTH);
        --shell->rx_used;

        if (byte == '\r' || byte == '\n') {
            if (byte == '\n' && shell->previous_cr) {
                shell->previous_cr = false;
                continue;
            }

            shell->previous_cr = byte == '\r';

            if (shell->line_overflow) {
                ++shell->invalid;
                shell->line_length   = 0U;
                shell->line_overflow = false;
                shell_write(shell, "ERR EINVAL: line too long\r\n");
                continue;
            }

            shell->line[shell->line_length] = '\0';
            execute_line(shell, shell->line);
            shell->line_length = 0U;
            continue;
        }

        shell->previous_cr = false;
        if (shell->line_length >= DEBUG_SHELL_LINE_MAX) {
            shell->line_overflow = true;
            continue;
        }

        shell->line[shell->line_length] = (char)byte;
        ++shell->line_length;
    }

    return UINT64_MAX;
}

/**
 * @brief 读取统计快照。
 * @param[in] shell 对象。
 * @param[out] out 统计。
 */
void debug_shell_get_stats(const debug_shell_t *shell, debug_shell_stats_t *out)
{
    if (shell == NULL || out == NULL) {
        return;
    }

    out->commands  = shell->commands;
    out->invalid   = shell->invalid;
    out->overflows = shell->overflows;
    out->rejected  = shell->rejected;
}
