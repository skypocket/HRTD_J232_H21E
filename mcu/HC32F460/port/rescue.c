/** @file rescue.c @brief HC32F460 Bootloader，USART3 直连恢复。 */
#include "rescue.h"
#include "j232_transfer.h"
#include "j232_endian.h"

bool rescue_byte(rescue_t *state, uint8_t byte, h21e_record_t *out)
{
    h21e_record_t in;
    if (!h21e_receive_uart(&state->rx, byte, &in) || !in.token) return false;
    out->type = in.type | J232_RESPONSE;
    out->token = in.token;
    if (in.type == RESCUE_HELLO) {
        if (in.length != 8U || j232_read_le32(in.payload) != FW_TARGET ||
            j232_read_le32(in.payload + 4) != FW_ABI) return false;
        state->active = true;
        out->length = 9;
        out->payload[0] = J232_OK;
        j232_write_le32(out->payload + 1, FW_TARGET);
        j232_write_le32(out->payload + 5, FW_ABI);
        return true;
    }
    if (!state->active || in.type < J232_BEGIN || in.type > J232_RESET) return false;
    uint16_t n = 0;
    out->payload[0] = update_command(in.type, in.payload, in.length, out->payload + 1, &n);
    out->length = n + 1U;
    return true;
}

#ifndef OTA_TEST
#include "hc32_ll.h"

/* 不使用应用的 DMA、中断或 SysTick 回调。轮询计时仅用于串口空闲，
 * 擦写期间漏记的毫秒不影响 SWDT。 */
static bool start_uart(void)
{
    LL_PERIPH_WE(LL_PERIPH_ALL);
    if (EFM_SetWaitCycle(EFM_WAIT_CYCLE3) != LL_OK || CLK_HrcCmd(ENABLE) != LL_OK) return false;
    CLK_SetSysClockSrc(CLK_SYSCLK_SRC_HRC);
    SystemCoreClockUpdate();
    FCG_Fcg1PeriphClockCmd(FCG1_PERIPH_USART3, ENABLE);
    GPIO_SetFunc(GPIO_PORT_C, GPIO_PIN_07, GPIO_FUNC_32);
    GPIO_SetFunc(GPIO_PORT_C, GPIO_PIN_08, GPIO_FUNC_33);
    stc_usart_uart_init_t cfg = {0};
    (void)USART_UART_StructInit(&cfg);
    cfg.u32Baudrate = 115200U;
    if (USART_UART_Init(CM_USART3, &cfg, NULL) != LL_OK) return false;
    USART_FuncCmd(CM_USART3, USART_TX | USART_RX, ENABLE);
    SysTick->LOAD = SystemCoreClock / 1000U - 1U;
    SysTick->VAL = 0U;
    SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_ENABLE_Msk;
    return true;
}

static void send_reply(const h21e_record_t *out)
{
    uint8_t data[H21E_UART_FRAME_MAX];
    const size_t n = h21e_encode_uart(out, data);
    for (size_t i = 0; i < n; ++i) {
        while (!(CM_USART3->SR & USART_FLAG_TX_EMPTY)) { }
        CM_USART3->TDR = data[i];
    }
    while (!(CM_USART3->SR & USART_FLAG_TX_CPLT)) { }
}

void rescue_window(bool bootable)
{
    rescue_t state = {0};
    uint32_t idle = 0, gap = 0;
    if (!start_uart()) return;
    update_rescue_mode(bootable);
    for (;;) {
        if (SysTick->CTRL & SysTick_CTRL_COUNTFLAG_Msk) {
            if (++gap == 60U) h21e_uart_gap(&state.rx);
            if (++idle % 100U == 0U) update_kick();
            if (state.active && idle >= 15000U) NVIC_SystemReset();
            if (!state.active && bootable && idle >= 1200U) break;
        }
        const uint32_t flags = CM_USART3->SR;
        const uint32_t errors = flags & (USART_FLAG_OVERRUN | USART_FLAG_FRAME_ERR | USART_FLAG_PARITY_ERR);
        if (errors) {
            (void)CM_USART3->RDR;
            USART_ClearStatus(CM_USART3, errors);
            h21e_uart_gap(&state.rx);
        } else if (flags & USART_FLAG_RX_FULL) {
            h21e_record_t out;
            gap = 0;
            if (rescue_byte(&state, (uint8_t)CM_USART3->RDR, &out)) {
                update_kick();
                send_reply(&out);
                if (update_reset_pending()) NVIC_SystemReset();
                idle = 0;
            }
        }
    }
    SysTick->CTRL = 0;
    SysTick->VAL = 0;
    (void)USART_DeInit(CM_USART3);
    FCG_Fcg1PeriphClockCmd(FCG1_PERIPH_USART3, DISABLE);
}
#endif
