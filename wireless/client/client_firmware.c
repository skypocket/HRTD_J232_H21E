/**
 * @file client_firmware.c
 * @brief HiSpark Client 角色任务接入
 * @details 把 UART 字节、SDK 事件和本地 PPS 观测送入 hd21e_client 状态机。
 *          Client 常醒，主循环按固定预算轮询；所有连接路由由角色任务串行执行。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版，迁移到设计公开 API 并增加台架本地 PPS 时基。
 */
#include "hd21e_client.h"
#include "client_pps_board.h"
#include "client_radio.h"
#include "h21e_fw_role.h"
#include "hrtd_j232_version.h"
#include "h21e_fw_uart.h"

#include "tcxo.h"
#include "gpio.h"
#include "pm_pmu.h"

#include <string.h>

enum {
    CLIENT_TICK_BUDGET           = 4U,
    CLIENT_PPS_AUTO_DOMAIN       = 2U,
    CLIENT_PPS_AUTO_FIRST_SECOND = 0U,
    CLIENT_PPS_AUTO_WIDTH_US     = 10000U,
    CLIENT_IDLE_PLAN_START_US    = 660000U,
    CLIENT_PLAN_END_US           = 700000U,
    CLIENT_PLAN_KIND             = 0x11U,
    CLIENT_PLAN_SIZE             = 8U
};

#define CLIENT_NRST_GPIO S_MGPIO21

static hd21e_client_t s_client;          /**< 汇集侧唯一角色状态。 */
static hd21e_pps_t s_pps;                /**< 角色任务驱动的 PPS 状态与首沿锚点。 */
static uint64_t s_epoch_base_us;         /**< 本地相对秒起点。 */
static uint32_t s_epoch_second;          /**< 本地相对秒号。 */
static bool s_epoch_valid;               /**< 是否已经建立台架时基。 */
static _Atomic bool s_shell_mode = true; /**< 角色任务切换模式，SDK 日志任务和中断只读。 */
static bool s_skip_lf;                   /**< 跳过 CRLF 中 CR 后面的 LF。 */
static char s_shell_line[96];            /**< 文本命令行缓冲。 */
static size_t s_shell_length;            /**< 当前行字节数。 */
static uint8_t s_data_plus_count;        /**< 二进制模式下连续 '+' 数量，用于 +++ 返回。 */
static uint64_t s_plan_sent_until_us;    /**< 最近一次受理的计划窗截止时刻。 */
static uint64_t s_idle_attempt_until_us; /**< 最近一次自动计划尝试对应的窗口。 */
static uint32_t s_idle_plans_sent;       /**< SDK 已受理的自动 IDLE 计划数。 */
static uint32_t s_idle_last_second;      /**< 最近发起自动广播的 PPS 秒号。 */
static uint32_t s_idle_last_offset_us;   /**< 最近自动广播尝试距 PPS 上升沿的微秒。 */

/**
 * @brief 查询是否至少有一个对端节点连接并订阅完成。
 * @return 任一已安装节点在线时为 true。
 * @note 角色任务串行调用；使用公开 peer_get() 查询，不直接访问路由内部。
 */
static bool client_link_online(void)
{
    for (uint8_t node = 1U; node <= 3U; ++node) {
        hd21e_peer_t peer = {0};

        if (hd21e_client_peer_get(&s_client, node, &peer) == OK) {
            return true;
        }
    }

    return false;
}

/**
 * @brief 向 UART 发送一段可读文本。
 * @param[in] text 以 NUL 结尾的文本。
 */
static void client_send_text(const char *text)
{
    if (text != NULL) {
        (void)h21e_fw_uart_send_text(text, strlen(text));
    }
}

/**
 * @brief 以十进制文本发送一个 32 位无符号数。
 * @param[in] value 待发送数值。
 */
static void client_send_uint(uint32_t value)
{
    char digits[10];
    size_t position = sizeof(digits);

    do {
        digits[--position] = (char)('0' + (value % 10U));
        value /= 10U;
    } while (value != 0U);

    (void)h21e_fw_uart_send_text(digits + position, sizeof(digits) - position);
}

/**
 * @brief 发送 Shell/AT 命令提示符。
 */
static void client_send_prompt(void)
{
    client_send_text("> ");
}

/**
 * @brief 发送当前 UART 配置行。
 */
static void client_send_uart_line(void)
{
    client_send_text("uart=");
    client_send_uint((uint32_t)CONFIG_HRTD_J232_UART_BAUD);
    client_send_text("\r\n");
}

/**
 * @brief 发送 PPS 状态行。
 */
static void client_send_pps_line(void)
{
    hd21e_pps_status_t pps = {0};

    hd21e_pps_get_status(&s_pps, &pps);
    client_send_text("pps state=");
    client_send_uint(pps.state);
    client_send_text(" domain=");
    client_send_uint(pps.time_domain);
    client_send_text(" last_second=");
    client_send_uint(pps.last_second);
    client_send_text(" pulse_count=");
    client_send_uint(pps.pulse_count);
    client_send_text("\r\n");
}

/**
 * @brief 发送 A/B/C 三个节点的连接状态。
 */
static void client_send_link_lines(void)
{
    static const char *const names[] = {"A", "B", "C"};

    for (uint8_t node = 1U; node <= 3U; ++node) {
        hd21e_peer_t peer = {0};

        client_send_text("link ");
        client_send_text(names[node - 1U]);
        if (hd21e_client_peer_get(&s_client, node, &peer) == OK) {
            client_send_text("=online gen=");
            client_send_uint(peer.generation);
            client_send_text(" max=");
            client_send_uint(peer.max_value);
            client_send_text(" queued=");
            client_send_uint(peer.queued);
            client_send_text("\r\n");
        } else {
            client_send_text("=offline\r\n");
        }
    }
}

/**
 * @brief 输出分别来自建链、配对请求、配对完成与断开的状态码。
 * @param[in] diag 本次 Shell 查询复制出的非空诊断快照。
 * @note 请求返回和异步结果可能来自不同连接；计数用于定位故障阶段。
 */
static void client_send_pair_line(const client_radio_diag_t *diag)
{
    client_send_text("sle: pairing req=");
    client_send_uint(diag->pair_requests);
    client_send_text(" request_rc=");
    client_send_uint(diag->pair_request_status);
    client_send_text(" callback_rc=");
    client_send_uint(diag->pair_callback_status);
    client_send_text(" conn_pair_state=");
    client_send_uint(diag->connected_pair_state);
    client_send_text(" disc_reason=");
    client_send_uint(diag->disconnect_reason);
    client_send_text(" clear=");
    client_send_uint(diag->pair_clear_attempted ? 1U : 0U);
    client_send_text(" clear_rc=");
    client_send_uint(diag->pair_clear_status);
    client_send_text("\r\n");
}

/**
 * @brief 输出 SSAP 回调安装、MTU 请求与原始回调的信息。
 * @param[in] diag 本次 Shell 查询复制出的非空诊断快照。
 * @note 请求与回调字段分别来自各自最近一次调用，便于区分未送达与被过滤。
 */
static void client_send_mtu_line(const client_radio_diag_t *diag)
{
    client_send_text("sle: ssap client=");
    client_send_uint(diag->ssap_client_id);
    client_send_text(" register_rc=");
    client_send_uint(diag->ssap_client_status);
    client_send_text(" callback_register_rc=");
    client_send_uint(diag->ssap_callback_status);
    client_send_text(" sec=");
    client_send_uint(diag->security_status);
    client_send_text(" mtu_req=");
    client_send_uint(diag->mtu_requests);
    client_send_text(" request_rc=");
    client_send_uint(diag->mtu_request_status);
    client_send_text(" cb_client=");
    client_send_uint(diag->mtu_callback_client_id);
    client_send_text(" cb_rc=");
    client_send_uint(diag->mtu_callback_status);
    client_send_text(" cb_mtu=");
    client_send_uint(diag->mtu_callback_size);
    client_send_text("\r\nsle: write req=");
    client_send_uint(diag->write_requests);
    client_send_text(" request_rc=");
    client_send_uint(diag->write_request_status);
    client_send_text(" callback_rc=");
    client_send_uint(diag->write_callback_status);
    client_send_text(" handle=");
    client_send_uint(diag->write_callback_handle);
    client_send_text(" type=");
    client_send_uint(diag->write_callback_type);
    client_send_text("\r\n");
}

/**
 * @brief 发送 SLE 扫描、连接、配对、MTU 与订阅诊断快照。
 * @note 在 Client 命令任务中运行；所有字段使用同一次快照。
 */
static void client_send_sle_lines(void)
{
    client_radio_diag_t diag = {0};

    client_radio_get_diag(&diag);
    client_send_text("sle: en=");
    client_send_uint(diag.sdk_enabled ? 1U : 0U);
    client_send_text(" enst=");
    client_send_uint(diag.enable_status);
    client_send_text(" seek=");
    client_send_uint(diag.seeking ? 1U : 0U);
    client_send_text(" connecting=");
    client_send_uint(diag.connecting);
    client_send_text(" links=");
    client_send_uint(diag.connected_mask);
    client_send_text(" online=");
    client_send_uint(diag.online_mask);
    client_send_text("\r\nsle: scan req=");
    client_send_uint(diag.scan_requests);
    client_send_text(" ok=");
    client_send_uint(diag.scan_request_ok);
    client_send_text(" fail=");
    client_send_uint(diag.scan_request_fail);
    client_send_text(" result=");
    client_send_uint(diag.scan_results);
    client_send_text(" match=");
    client_send_uint(diag.scan_matches);
    client_send_text(" stops=");
    client_send_uint(diag.scan_stops);
    client_send_text(" stopok=");
    client_send_uint(diag.scan_stop_ok);
    client_send_text(" stopfail=");
    client_send_uint(diag.scan_stop_fail);
    client_send_text(" last=");
    client_send_uint(diag.scan_last_status);
    client_send_text("\r\nsle: conn req=");
    client_send_uint(diag.connect_requests);
    client_send_text(" ok=");
    client_send_uint(diag.connect_request_ok);
    client_send_text(" fail=");
    client_send_uint(diag.connect_request_fail);
    client_send_text(" last=");
    client_send_uint(diag.connect_last_status);
    client_send_text(" events=");
    client_send_uint(diag.connected_events);
    client_send_text(" down=");
    client_send_uint(diag.disconnected_events);
    client_send_text(" pair=");
    client_send_uint(diag.pair_ok);
    client_send_text("/");
    client_send_uint(diag.pair_fail);
    client_send_text(" mtu=");
    client_send_uint(diag.mtu_ok);
    client_send_text("/");
    client_send_uint(diag.mtu_fail);
    client_send_text(" prop=");
    client_send_uint(diag.property_events);
    client_send_text(" disc=");
    client_send_uint(diag.discover_ok);
    client_send_text("/");
    client_send_uint(diag.discover_fail);
    client_send_text(" sub=");
    client_send_uint(diag.subscribe_ok);
    client_send_text("/");
    client_send_uint(diag.subscribe_fail);
    client_send_text(" value=");
    client_send_uint(diag.value_events);
    client_send_text("\r\nsle: evt=");
    client_send_uint(diag.event_count);
    client_send_text(" drop=");
    client_send_uint(diag.event_dropped);
    client_send_text(" lastkind=");
    client_send_uint(diag.last_event_kind);
    client_send_text(" laststatus=");
    client_send_uint(diag.last_event_status);
    client_send_text("\r\n");
    client_send_pair_line(&diag);
    client_send_mtu_line(&diag);
}

/**
 * @brief 输出最近广播对应的 PPS 窗口和各 SDK 阶段返回码。
 */
static void client_send_compact_line(void)
{
    client_radio_diag_t diag = {0};

    client_radio_get_diag(&diag);
    client_send_text("idle_plans_sent=");
    client_send_uint(s_idle_plans_sent);
    client_send_text(" attempt=");
    client_send_uint(diag.compact_attempts);
    client_send_text(" second=");
    client_send_uint(s_idle_last_second);
    client_send_text(" offset_us=");
    client_send_uint(s_idle_last_offset_us);
    client_send_text(" stage=");
    client_send_uint(diag.compact_stage);
    client_send_text(" param_rc=");
    client_send_uint(diag.compact_param_rc);
    client_send_text(" data_rc=");
    client_send_uint(diag.compact_data_rc);
    client_send_text(" start_rc=");
    client_send_uint(diag.compact_start_rc);
    client_send_text(" stop_rc=");
    client_send_uint(diag.compact_stop_rc);
    client_send_text(" start_events=");
    client_send_uint(diag.compact_started);
    client_send_text(" start_event_rc=");
    client_send_uint(diag.compact_start_event_rc);
    client_send_text(" start_left_us=");
    client_send_uint(diag.compact_start_offset_us);
    client_send_text("\r\n");
}

/**
 * @brief 发送状态摘要。
 * @param[in] at true 表示 AT 命令，末尾输出 OK；false 表示 Shell，末尾输出提示符。
 */
static void client_send_status(bool at)
{
    client_send_text("HRTD-J232 Client\r\n");
    client_send_text("fw=");
    client_send_text(HRTD_J232_FW_VERSION);
    client_send_text("\r\n");
    client_send_uart_line();
    client_send_text("mode=CMD\r\n");
    client_send_pps_line();
    client_send_link_lines();
    client_send_sle_lines();
    client_send_compact_line();

    if (at) {
        client_send_text("OK\r\n");
    } else {
        client_send_prompt();
    }
}

/**
 * @brief 发送 Shell/AT 帮助。
 * @param[in] at true 表示 AT 命令，末尾输出 OK；false 表示 Shell，末尾输出提示符。
 */
static void client_send_help(bool at)
{
    client_send_text("HRTD-J232 Client commands\r\n");
    client_send_text(" help  status  link\r\n");
    client_send_text(" pps status | pps stop\r\n");
    client_send_text(" pps start <domain> <second> <width_us>\r\n");
    client_send_text(" mode | mode data | data\r\n");
    client_send_text("AT: AT, AT+HELP?, AT+STATUS?, AT+LINK?, AT+PPS?, AT+GROUP?, AT+GROUP=n\r\n");
    client_send_text("AT+PPS=START,<domain>,<second>,<width_us>\r\n");
    client_send_text("AT+PPS=STOP, AT+MODE?, AT+MODE=1, AT+BAUD?\r\n");
    client_send_text("+++ returns from H21E data mode to command mode\r\n");

    if (at) {
        client_send_text("OK\r\n");
    } else {
        client_send_prompt();
    }
}

/**
 * @brief 解析一个十进制无符号数，跳过前导空格和逗号。
 * @param[in,out] cursor 解析游标。
 * @param[out] out 解析结果。
 * @return 至少解析到一位数字且未溢出时为 true。
 */
static bool client_parse_u32(const char **cursor, uint32_t *out)
{
    while (**cursor == ' ' || **cursor == ',') {
        ++*cursor;
    }
    if (**cursor < '0' || **cursor > '9') {
        return false;
    }

    uint32_t value = 0U;

    while (**cursor >= '0' && **cursor <= '9') {
        uint32_t digit = (uint32_t)(**cursor - '0');

        if (value > (UINT32_MAX - digit) / 10U) {
            return false;
        }
        value = value * 10U + digit;
        ++*cursor;
    }

    *out = value;
    return true;
}

/**
 * @brief 解析 PPS 启动的三个参数。
 * @param[in] args 参数文本。
 * @param[out] domain 时间域。
 * @param[out] second 首个共同秒。
 * @param[out] width_us 脉宽。
 * @return 三个参数均合法时为 true。
 */
static bool client_parse_three(const char *args, uint16_t *domain, uint32_t *second,
                               uint16_t *width_us)
{
    const char *cursor     = args;
    uint32_t parsed_domain = 0U;
    uint32_t parsed_second = 0U;
    uint32_t parsed_width  = 0U;

    if (!client_parse_u32(&cursor, &parsed_domain) ||
        !client_parse_u32(&cursor, &parsed_second) ||
        !client_parse_u32(&cursor, &parsed_width) ||
        parsed_domain > 0xFFFFU || parsed_width > 0xFFFFU) {
        return false;
    }

    *domain   = (uint16_t)parsed_domain;
    *second   = parsed_second;
    *width_us = (uint16_t)parsed_width;
    return true;
}

/**
 * @brief 启动 PPS 并返回文本结果。
 * @param[in] args 三个参数文本。
 * @param[in] at true 返回 AT 格式，false 返回 Shell 格式。
 */
static void client_pps_start(const char *args, bool at)
{
    uint16_t domain   = 0U;
    uint32_t second   = 0U;
    uint16_t width_us = 0U;

    if (!client_parse_three(args, &domain, &second, &width_us)) {
        if (at) {
            client_send_text("ERROR\r\n");
        } else {
            client_send_text("invalid arguments\r\n");
            client_send_prompt();
        }
        return;
    }

    status_t status = hd21e_pps_start(&s_pps, domain, second, width_us);

    if (at) {
        client_send_text(status == OK ? "OK\r\n" : "ERROR\r\n");
    } else {
        client_send_text("pps start status=");
        client_send_uint((uint32_t)status);
        client_send_text("\r\n");
        client_send_prompt();
    }
}

/**
 * @brief 停止 PPS 并返回文本结果。
 * @param[in] at true 返回 AT 格式，false 返回 Shell 格式。
 */
static void client_pps_stop(bool at)
{
    status_t status = hd21e_pps_stop(&s_pps);

    if (at) {
        client_send_text(status == OK ? "OK\r\n" : "ERROR\r\n");
    } else {
        client_send_text("pps stop status=");
        client_send_uint((uint32_t)status);
        client_send_text("\r\n");
        client_send_prompt();
    }
}

/**
 * @brief 覆盖 LiteOS 的弱钩子。DATA 模式下 UART0 只发送 H21E 帧。
 * @return 仅串口处于命令模式时允许系统日志输出。
 */
bool osal_printk_control(void)
{
    return s_shell_mode;
}

/**
 * @brief 切换到 H21E 二进制透传模式并生成 BOOT 报告。
 * @param[out] report 生成上电 BOOT 记录。
 * @return 总是 true。
 */
static bool client_enter_data_mode(h21e_record_t *report)
{
    s_shell_mode      = false;
    s_data_plus_count = 0U;
    h21e_make_boot(report);
    return true;
}

/**
 * @brief 执行一行 Shell 或 AT 命令。
 * @param[in,out] line 以 NUL 结尾的命令行，可原地裁剪空格。
 * @param[out] report 切换到数据模式时写入 BOOT 报告。
 * @return 生成了 H21E 报告时为 true。
 */
static bool client_shell_execute(char *line, h21e_record_t *report)
{
    while (*line == ' ') {
        ++line;
    }

    size_t length = strlen(line);

    while (length > 0U && line[length - 1U] == ' ') {
        line[--length] = '\0';
    }

    if (line[0] == '\0') {
        return false;
    }

    bool at = line[0] == 'A' && line[1] == 'T';

    if (at) {
        if (strcmp(line, "AT") == 0) {
            client_send_text("OK\r\n");
        } else if (strcmp(line, "AT+HELP?") == 0) {
            client_send_help(true);
        } else if (strcmp(line, "AT+GROUP?") == 0) {
            client_send_text("+GROUP:");
            client_send_uint(client_radio_group());
            for (uint8_t i = 1U; i <= 3U; ++i) {
                client_send_text(",");
                client_send_uint(client_radio_device(i));
            }
            client_send_text("\r\nOK\r\n");
        } else if (strncmp(line, "AT+GROUP=", 9U) == 0) {
            const char *cursor = line + 9;
            uint32_t group;
            if (*cursor >= '0' && *cursor <= '9' && client_parse_u32(&cursor, &group) && !*cursor &&
                group && group <= UINT16_MAX && client_radio_select((uint16_t)group)) {
                client_send_text("+GROUP:");
                client_send_uint(group);
                client_send_text("\r\nOK\r\n");
            } else client_send_text("ERROR\r\n");
        } else if (strcmp(line, "AT+STATUS?") == 0) {
            client_send_text("+STATUS:\r\n");
            client_send_status(true);
        } else if (strcmp(line, "AT+LINK?") == 0) {
            client_send_link_lines();
            client_send_text("OK\r\n");
        } else if (strcmp(line, "AT+PPS?") == 0) {
            client_send_pps_line();
            client_send_text("OK\r\n");
        } else if (strncmp(line, "AT+PPS=START", 12U) == 0 && line[12] == ',') {
            client_pps_start(line + 12, true);
        } else if (strcmp(line, "AT+PPS=STOP") == 0) {
            client_pps_stop(true);
        } else if (strcmp(line, "AT+MODE?") == 0) {
            client_send_text("+MODE:CMD\r\nOK\r\n");
        } else if (strcmp(line, "AT+MODE=1") == 0) {
            client_send_text("OK\r\n");
            return client_enter_data_mode(report);
        } else if (strcmp(line, "AT+MODE=0") == 0) {
            client_send_text("OK\r\n");
        } else if (strcmp(line, "AT+BAUD?") == 0) {
            client_send_text("+BAUD:");
            client_send_uint((uint32_t)CONFIG_HRTD_J232_UART_BAUD);
            client_send_text("\r\nOK\r\n");
        } else {
            client_send_text("ERROR\r\n");
        }
        return false;
    }

    if (strcmp(line, "help") == 0) {
        client_send_help(false);
    } else if (strcmp(line, "status") == 0) {
        client_send_status(false);
    } else if (strcmp(line, "link") == 0) {
        client_send_link_lines();
        client_send_prompt();
    } else if (strcmp(line, "pps status") == 0) {
        client_send_pps_line();
        client_send_prompt();
    } else if (strncmp(line, "pps start", 9U) == 0 && line[9] == ' ') {
        client_pps_start(line + 9, false);
    } else if (strcmp(line, "pps stop") == 0) {
        client_pps_stop(false);
    } else if (strcmp(line, "mode") == 0) {
        client_send_text("mode=CMD\r\n");
        client_send_prompt();
    } else if (strcmp(line, "mode data") == 0 || strcmp(line, "data") == 0) {
        client_send_text("switching to H21E data mode\r\n");
        return client_enter_data_mode(report);
    } else {
        client_send_text("unknown command\r\n");
        client_send_prompt();
    }

    return false;
}

/**
 * @brief 向 Shell/AT 行缓冲喂入一个可打印字节。
 * @param[in] byte 输入字节。
 * @param[out] report 切换到数据模式时写入 BOOT 报告。
 * @return 生成了 H21E 报告时为 true。
 */
static bool client_shell_byte(uint8_t byte, h21e_record_t *report)
{
    if (byte == '\r' || byte == '\n') {
        if (s_shell_length == 0U) {
            return false;
        }
        s_shell_line[s_shell_length] = '\0';
        s_shell_length               = 0U;
        return client_shell_execute(s_shell_line, report);
    }

    if (byte == 0U) {
        s_shell_length = 0U;
        return false;
    }

    if (byte == 0x08U || byte == 0x7FU) {
        if (s_shell_length > 0U) {
            --s_shell_length;
        }
        return false;
    }

    if (byte >= 0x20U && byte <= 0x7EU) {
        if (s_shell_length < sizeof(s_shell_line) - 1U) {
            s_shell_line[s_shell_length++] = (char)byte;
        } else {
            s_shell_length = 0U;
            client_send_text("line too long\r\n");
            client_send_prompt();
        }
    }

    return false;
}

/**
 * @brief 发送 Client 启动后的 Shell/AT 提示。
 */
static void client_send_banner(void)
{
    client_send_text("HRTD-J232 Client AT/shell\r\n");
    client_send_uart_line();
    client_send_text("type help or AT+HELP?\r\n");
    client_send_prompt();
}

/**
 * @brief 让公共 SDK 事件泵推进连接状态。
 * @param[in] context 未使用。
 * @param[in,out] route Client 路由表。
 * @param[out] report SDK 事件形成的上报。
 * @return 产生上报时为 true。
 */
static bool platform_radio_step(void *context, h21e_client_t *route, h21e_record_t *report)
{
    (void)context;
    return client_radio_step(route, report);
}

/**
 * @brief 取 PPS 运行纪元，或在等待节点布防时维持本地连接调度。
 * @param[in] now_us 与 PPS 启动回调同源的 TCXO 微秒。
 * @return PPS 已运行时返回共同秒，否则返回仅供建立台架连接的相对秒。
 */
static timing_epoch_t local_epoch(uint64_t now_us)
{
    if (s_pps.state == HD21E_PPS_RUNNING) {
        return (timing_epoch_t){
            .time_domain = s_pps.time_domain, .second = s_pps.last_second, .pps_mono_us = s_pps.arm_us + (uint64_t)(s_pps.pulse_count - 1U) * 1000000U, .phase_valid = true, .second_valid = true, .quality = 1U};
    }

    if (!s_epoch_valid) {
        s_epoch_base_us = now_us;
        s_epoch_second  = 0U;
        s_epoch_valid   = true;
    }

    uint64_t elapsed = (now_us - s_epoch_base_us) / 1000000U;
    s_epoch_base_us += elapsed * 1000000U;
    s_epoch_second += (uint32_t)elapsed;

    timing_epoch_t epoch = {
        .time_domain  = 1U,
        .second       = s_epoch_second,
        .pps_tick     = 0U,
        .pps_mono_us  = s_epoch_base_us,
        .tick_hz      = 0U,
        .phase_valid  = true,
        .second_valid = true,
        .quality      = 1U};

    return epoch;
}

/**
 * @brief 提交紧凑广播，并防止同一计划窗提交两份互斥的计划。
 * @param[in] record 待发送的紧凑广播载荷。
 * @param[in] until_us 当前子窗的 TCXO 截止时间。
 * @return SDK 已受理广播时返回 true。
 */
static bool submit_compact_once(const h21e_record_t *record, uint64_t until_us)
{
    bool is_plan = record->payload[0] == CLIENT_PLAN_KIND;

    if ((is_plan && s_plan_sent_until_us == until_us) ||
        !client_radio_compact_send(record, until_us)) {
        return false;
    }
    if (is_plan) {
        s_plan_sent_until_us = until_us;
    }
    return true;
}

/**
 * @brief 将 GPIO21 配置为硬件复位输入，使底板 NRST 按键可复位模组。
 * @return PMU 接受复位引脚配置时为 true。
 */
static bool client_nrst_enable(void)
{
    return uapi_pmu_control(PMU_CONTROL_PIN_RESET_ENABLE, (uint8_t)CLIENT_NRST_GPIO) == ERRCODE_SUCC;
}

/**
 * @brief PPS 计划窗内没有主机广播待发时，提交无目标、无后续授权的 IDLE 计划。
 * @param[in] epoch 本轮 PPS 纪元，计划中的秒号取自实际已输出的 PPS。
 * @param[in] now_us 当前 TCXO 时刻。
 */
static void service_idle_plan(const timing_epoch_t *epoch, uint64_t now_us)
{
    uint64_t until_us = epoch->pps_mono_us + CLIENT_PLAN_END_US;

    if (s_pps.state != HD21E_PPS_RUNNING || s_client.group_count != 0U ||
        now_us < epoch->pps_mono_us + CLIENT_IDLE_PLAN_START_US || now_us >= until_us ||
        s_plan_sent_until_us == until_us || s_idle_attempt_until_us == until_us) {
        return;
    }

    h21e_record_t plan = {
        .type = H21E_COMPACT_TX, .length = CLIENT_PLAN_SIZE, .payload = {CLIENT_PLAN_KIND, 0x34U, 0x12U, (uint8_t)epoch->second, (uint8_t)(epoch->second >> 8U), (uint8_t)(epoch->second >> 16U), (uint8_t)(epoch->second >> 24U), 0U}};

    s_idle_attempt_until_us = until_us;
    s_idle_last_second      = epoch->second;
    s_idle_last_offset_us   = (uint32_t)(now_us - epoch->pps_mono_us);
    if (submit_compact_once(&plan, until_us)) {
        ++s_idle_plans_sent;
    }
}

/**
 * @brief 将底板 PPS 保持在初始低电平，初始化角色、自动启动 PPS 并启动 SDK 连接管理。
 * @return PPS、角色和 SDK 均成功提交时为 true。
 */
bool h21e_fw_role_start(void)
{
    const hd21e_client_cfg_t cfg = {
        .ctx          = NULL,
        .radio_step   = platform_radio_step,
        .pps          = &s_pps,
        .compact_send = submit_compact_once};

    if (!client_nrst_enable() ||
        client_pps_board_init(&s_pps) != OK ||
        hd21e_client_init(&s_client, &cfg) != OK ||
        hd21e_client_start(&s_client) != OK) {
        return false;
    }

    /*
     * PPS 上电默认启动，不再依赖 Shell 输入。启动失败只影响 PPS 状态，
     * 不阻塞后续无线初始化；pps status 会反映实际状态。
     */
    (void)hd21e_pps_start(&s_pps, CLIENT_PPS_AUTO_DOMAIN,
                          CLIENT_PPS_AUTO_FIRST_SECOND, CLIENT_PPS_AUTO_WIDTH_US);

    s_epoch_valid     = false;
    s_shell_mode      = true;
    s_skip_lf         = false;
    s_shell_length    = 0U;
    s_data_plus_count = 0U;
    if (!client_radio_start()) {
        return false;
    }

    client_send_banner();
    return true;
}

/**
 * @brief 丢弃 UART 缺口前尚未收齐的帧。
 */
void h21e_fw_role_gap(void)
{
    hd21e_client_uart_gap(&s_client);
}

/**
 * @brief 喂入一个 UART 字节并取出一条已生成的上报。
 * @param[in] byte 当前字节。
 * @param[in] now_us 公共角色接口的低 32 位时间；Client 使用完整 TCXO 微秒。
 * @param[out] report 非空应答缓冲，存在待发送报告时写入。
 * @return 是否生成上报。
 * @note 调试 Shell 默认接管文本命令；AT+MODE=1 或 mode data 后切换为
 *       H21E 二进制透传，连续 +++ 返回 Shell。二进制 DATA_TX 仍先进入节点/广播队列。
 */
bool h21e_fw_role_byte(uint8_t byte, uint32_t now_us, h21e_record_t *report)
{
    (void)now_us;

    if (s_skip_lf) {
        if (byte == '\n') {
            s_skip_lf = false;
            return false;
        }
        s_skip_lf = false;
    }

    if (s_shell_mode) {
        bool ready = client_shell_byte(byte, report);
        if (byte == '\r') {
            s_skip_lf = true;
        }
        return ready;
    }

    /* 仅帧间识别转义。镜像或波形中的连续加号属于二进制数据。 */
    const bool between = s_client.route.uart.length == 0U;
    if (byte == '+' && between) {
        ++s_data_plus_count;
        if (s_data_plus_count >= 3U) {
            s_data_plus_count = 0U;
            s_shell_mode      = true;
            hd21e_client_uart_gap(&s_client);
            client_send_banner();
        }
    } else {
        s_data_plus_count = 0U;
        (void)hd21e_client_feed_uart(&s_client, byte, uapi_tcxo_get_us());
    }

    return hd21e_client_take_report(&s_client, report) == OK;
}

/**
 * @brief 查询当前是否使用 H21E 二进制 UART 协议。
 * @return Shell/AT 模式为 false，二进制透传模式为 true。
 */
bool h21e_fw_role_use_binary(void)
{
    return !s_shell_mode;
}

/**
 * @brief 推进连接事件、PPS 窗口和发送队列。
 * @param[in] now_us 公共角色接口的低 32 位时间；Client 使用完整 TCXO 微秒。
 * @param[out] report 可空；为空时推进限时广播维护，保留所有待发送报告。
 * @return 是否生成上报。
 */
bool h21e_fw_role_poll(uint32_t now_us, h21e_record_t *report)
{
    (void)now_us;
    uint64_t current = uapi_tcxo_get_us();
    (void)hd21e_pps_step(&s_pps, current);
    current = uapi_tcxo_get_us();
    client_pps_board_pps_update(&s_pps, current);
    client_radio_compact_poll(current);
    client_pps_board_led_update(client_link_online(), current);
    if (report == NULL) {
        return false;
    }

    timing_epoch_t epoch = local_epoch(current);

    (void)hd21e_client_tick(&s_client, &epoch, current, CLIENT_TICK_BUDGET);
    service_idle_plan(&epoch, uapi_tcxo_get_us());

    if (s_shell_mode) {
        h21e_record_t ignored = {0};

        while (hd21e_client_take_report(&s_client, &ignored) == OK) {
        }
        return false;
    }

    return hd21e_client_take_report(&s_client, report) == OK;
}
