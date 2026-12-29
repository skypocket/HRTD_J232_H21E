/** @file 1555_irq_test.c @brief 通过驱动注册的接收回调重放分包及串口错误。 */
#include "h21e_fw_role.h"
#include "h21e_fw_uart.h"
#include "uart.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

rx_callback_t test_rx   = NULL;
bool test_dma_fail      = false;
static unsigned s_wakes = 0U;
void h21e_fw_server_notify(void)
{ ++s_wakes; }

int main(int argc, char **argv)
{
    assert(h21e_fw_uart_start() && test_rx != NULL);
    h21e_record_t boot = {0};
    h21e_make_boot(&boot);
    test_dma_fail = true;
    assert(!h21e_fw_uart_send(&boot) && h21e_fw_uart_can_sleep());
    assert(!h21e_fw_uart_send_text("x", 1U) && h21e_fw_uart_can_sleep());
    test_dma_fail = false;
    assert(h21e_fw_uart_send(&boot) && h21e_fw_uart_send_text("x", 1U));
    uint8_t data_byte = 0U;
    bool had_gap = false;
    test_rx(NULL, 1U, false);
    assert(h21e_fw_uart_take(&data_byte, 1U, &had_gap) == 0U && had_gap);
    test_rx(&data_byte, 1U, false);
    assert(h21e_fw_uart_take(&data_byte, 1U, &had_gap) == 1U && !had_gap);
    if (argc == 2 && strcmp(argv[1], "--no-capture") == 0) {
        puts("UART DMA retry and gap recovery passed");
        return 0;
    }
    FILE *f = fopen("build/1555_test.bin", "rb");
    assert(f);
    uint32_t times[3] = {0};
    uint8_t buf[74]   = {0};
    uint8_t data[96]  = {0};
    bool gap          = false;
    for (int i = 0; i < 6; i++) {
        assert(fread(times, sizeof(times[0]), 3, f) == 3 && fread(buf, 1, 74, f) == 74);
        uint8_t *p = buf + 25;
        for (unsigned split = 1; split < 50; split++) {
            h21e_uart_rx_t parser = {0};
            h21e_record_t record  = {0};
            for (unsigned j = 0; j < 49;) {
                unsigned n = split > 49 - j ? 49 - j : split;
                s_wakes    = 0;
                test_rx(p + j, (uint16_t)n, false);
                assert(s_wakes == 1);
                assert(h21e_fw_uart_take(data, sizeof data, &gap) == n && !gap);
                assert(!memcmp(data, p + j, n));
                for (unsigned k = 0; k < n; k++) assert(h21e_receive_uart(&parser, data[k], &record) == (j + k == 48));
                j += n;
            }
            assert(record.token == times[2] && record.type == H21E_DATA_TX);
        }
        test_rx(p, 16, false);
        test_rx(p + 16, 1, true);
        test_rx(p, 49, false);
        assert(h21e_fw_uart_take(data, sizeof data, &gap) == 49 && gap && !memcmp(data, p, 49));
    }
    fclose(f);
    puts("294 split-frame replays and 6 error recovery cases passed");
}
