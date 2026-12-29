/** @file 1437_replay.c @brief 通过现用 Server 接口回放本机保存的窗口与发送记录。 */
#include "server.h"
#include <stdio.h>
#include <assert.h>
static bool s_accept = false;
static bool submit(void *ctx, const uint8_t *frame, size_t length)
{
    (void)ctx;
    (void)frame;
    (void)length;
    return s_accept;
}
int main(void)
{
    for (int mode = 0; mode < 2; mode++) {
        s_accept            = mode != 0;
        h21e_server_t s     = {0};
        h21e_record_t r     = {0};
        h21e_server_tx_t tx = {.sender = {.submit = submit, .max_value = 128}, .node = 1, .worst_us = 10000};
        FILE *f             = fopen("build/1437_tx.bin", "rb");
        assert(f);
        server_set_ready(&s, true, &r);
        int b = 0;
        int n = 0;
        int w = 0;
        while ((b = fgetc(f)) != EOF) {
            if (server_receive_uart(&s, &tx, (uint8_t)b, &r)) {
                if (r.type == H21E_WINDOW_STATE) {
                    w++;
                    tx.now_us = s.opened + 10000;
                    server_poll_window(&s, tx.now_us, 7, &r);
                } else {
                    assert(r.type == H21E_TX_RESULT && r.length >= 2U);
                    assert(r.payload[0] == (s_accept ? 0U : 1U));
                    assert(r.payload[1] == (s_accept ? 1U : 0U));
                    n++;
                    printf("submit=%d type=%02x token=%u result=%02x %02x\n", mode, r.type, r.token, r.payload[0], r.payload[1]);
                }
            }
        }
        assert(w == 120 && n == 2);
        fclose(f);
    }
}
