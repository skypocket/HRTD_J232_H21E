/** @file 1555_replay.c @brief 通过现用 Server 接口回放本机保存的窗口与发送记录。 */
#include "server.h"
#include <stdio.h>
#include <assert.h>
static bool submit(void *ctx, const uint8_t *b, size_t n)
{
    (void)ctx;
    (void)b;
    (void)n;
    return true;
}
int main(void)
{
    for (int delayed = 0; delayed < 2; ++delayed) {
        FILE *f = fopen("build/1555_test.bin", "rb");
        assert(f);
        for (int i = 0; i < 6; ++i) {
            h21e_server_t s     = {0};
            h21e_record_t out   = {0};
            h21e_server_tx_t tx = {.sender = {.submit = submit, .max_value = 128}, .node = 1, .worst_us = 120000, .now_us = 250};
            uint32_t times[3]   = {0};
            uint8_t frame[74]   = {0};
            assert(fread(times, sizeof(times[0]), 3, f) == 3 && fread(frame, 1, 74, f) == 74);
            server_set_ready(&s, true, &out);
            for (int j = 0; j < 25; j++) assert(server_receive_uart(&s, &tx, frame[j], &out) == (j == 24));
            assert(server_poll_window(&s, times[0], SERVER_TX, &out));
            tx.now_us = times[delayed];
            if (delayed) assert(server_poll_window(&s, tx.now_us, 0, &out));
            for (int j = 25; j < 74; j++) assert(server_receive_uart(&s, &tx, frame[j], &out) == (j == 73));
            assert(out.type == H21E_TX_RESULT && out.token == times[2]);
            printf("%u:%02x%02x ", times[2], out.payload[0], out.payload[1]);
            assert(out.payload[0] == delayed);
        }
        puts("");
        fclose(f);
    }
}
