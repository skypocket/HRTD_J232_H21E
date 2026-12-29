/** @file test_client_data_log.c @brief 用真实角色入口验证 Shell、二进制帧与日志互斥。 */
#include "client_pps_board.h"
#include "client_radio.h"
#include "h21e_fw_role.h"
#include "h21e_fw_uart.h"
#include <assert.h>
#include <stdio.h>
bool osal_printk_control(void);
static bool start(void *ctx, uint16_t width)
{
    (void)ctx;
    return width != 0U;
}
static void stop(void *ctx)
{ (void)ctx; }
static uint64_t now(void *ctx)
{
    (void)ctx;
    return 1000000U;
}
status_t client_pps_board_init(hd21e_pps_t *pps)
{
    const hd21e_pps_ops_t ops = {.start = start, .stop = stop, .now = now};
    return hd21e_pps_init(pps, &ops);
}
void client_pps_board_pps_update(const hd21e_pps_t *pps, uint64_t us)
{
    (void)pps;
    (void)us;
}
void client_pps_board_led_update(bool online, uint64_t us)
{
    (void)online;
    (void)us;
}
static uint16_t test_group = 1U;
uint16_t client_radio_group(void) { return test_group; }
uint16_t client_radio_device(uint8_t node) { return node; }
bool client_radio_select(uint16_t group) { test_group = group; return true; }

bool client_radio_start(void)
{ return true; }
bool client_radio_step(h21e_client_t *c, h21e_record_t *r)
{
    (void)c;
    (void)r;
    return false;
}
bool client_radio_compact_send(const h21e_record_t *r, uint64_t end)
{
    (void)r;
    (void)end;
    return false;
}
void client_radio_compact_poll(uint64_t us)
{ (void)us; }
void client_radio_get_diag(client_radio_diag_t *out)
{ *out = (client_radio_diag_t){0}; }
bool h21e_fw_uart_send_text(const char *s, size_t n)
{ return s != NULL && n > 0U; }

int main(void)
{
    assert(h21e_fw_role_start());
    const char *cmds[] = {"data\r", "mode data\n", "AT+MODE=1\r"};
    h21e_record_t r    = {0};
    const char *group_cmd = "AT+GROUP=65535\rAT+GROUP?\rAT+GROUP=0\rAT+GROUP=65536\rAT+GROUP=7x\r";
    for (const char *c = group_cmd; *c; ++c) (void)h21e_fw_role_byte((uint8_t)*c, 0, &r);
    assert(test_group == 65535U);
    for (int i = 0; i < 3; i++) {
        assert(osal_printk_control() && !h21e_fw_role_use_binary());
        int count = 0;
        for (const char *c = cmds[i]; *c; c++) count += h21e_fw_role_byte((uint8_t)*c, 0, &r);
        assert(count == 1 && r.type == H21E_BOOT);
        assert(h21e_fw_role_use_binary() && !osal_printk_control());
        h21e_record_t binary             = {.type = H21E_DATA_TX, .token = 1U, .length = 15U, .payload = {[12] = '+', [13] = '+', [14] = '+'}};
        uint8_t raw[H21E_UART_FRAME_MAX] = {0};
        const size_t len                 = h21e_encode_uart(&binary, raw);
        for (size_t j = 0U; j < len; ++j) (void)h21e_fw_role_byte(raw[j], 0U, &r);
        assert(h21e_fw_role_use_binary() && !osal_printk_control());
        for (int j = 0; j < 3; j++) {
            assert(!osal_printk_control());
            h21e_fw_role_byte('+', 0, &r);
        }
        assert(osal_printk_control() && !h21e_fw_role_use_binary());
    }
    puts("3 DATA entries, BOOT and +++ mode tests passed");
}