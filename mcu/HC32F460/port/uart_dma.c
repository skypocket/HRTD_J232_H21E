/** @file uart_dma.c @brief USART1 H21E 通信与 DMA 字节流适配。 */
#include "main.h"
#include "usart.h"
#include "hc32_ll.h"
#include "dma_channels.h"
#include "uart6_dma.h"
#include "h21e_wire.h"
#include "sampling.h"
#include "device/os.h"
#include <string.h>

enum {
    UART_RING          = ACQ_BENCH_BOOST ? 8192U : (ACQ_ADC_FAST ? 2048U : 1024U),
    UART_RING_US       = UART_RING * 10U,
    UART_TX_TIMEOUT_MS = 5U
};
/* 不高于 32 MHz 时将 ADC1 直写录波环专用的 DMA1 与 USART1 收发隔离。 */
#if ACQ_ADC_FAST && ACQ_SYSCLK_MHZ <= 32
#define UART_RX_DMA CM_DMA2
#define UART_RX_EVENT AOS_DMA2_1
#else
#define UART_RX_DMA CM_DMA1
#define UART_RX_EVENT AOS_DMA1_1
#endif
#define UART_TX_DMA_ERRORS (DMA_FLAG_TRANS_ERR_CH3 | DMA_FLAG_REQ_ERR_CH3)
/* 慢采样目标在同一块 4 KiB DMA 区还要留出 2 KiB 供 ADC1 使用。 */
static stc_dma_llp_descriptor_t s_rx_reload __attribute__((section(".bss.acq_dma"), aligned(32)));
#if ACQ_BENCH_BOOST
/* 8 MHz 时服务间隔实测接近 40 ms，8 KiB 环可覆盖 81.92 ms。由链接器分配到普通读写区，台架核对 SRAMH 地址。 */
static uint8_t s_rx[UART_RING] __attribute__((aligned(4)));
#else
static uint8_t s_rx[UART_RING] __attribute__((section(".bss.acq_dma"), aligned(4)));
#endif
static uint8_t s_tx[H21E_UART_FRAME_MAX] __attribute__((section(".bss.acq_dma"), aligned(4))); /**< 线发送完成前由 DMA 独占。 */
static uint32_t s_read;                                                                        /**< 已消费的 RX 环偏移。 */
static uint32_t s_seen;                                                                        /**< 上一次采集的 DMA 写入位置。 */
static uint32_t s_pending;                                                                     /**< 仍未交付给帧解析器的字节数。 */
static uint64_t s_checked;                                                                     /**< 上次读取游标时刻，用于识别整圈覆盖。已在主任务串行访问。 */
static volatile uint32_t s_tx_started_ms;                                                      /**< 最新在途记录的毫秒节拍。 */
static volatile bool s_tx_active;                                                              /**< 记录占用发送缓冲直至最后停止位。 */
static volatile bool s_tx_dma_done;                                                            /**< 最后一字节已写进 UART，或记录仅有一字节。 */
static volatile uint32_t s_tx_dma_completed;                                                   /**< 供台架核对的 DMA 整帧完成数。 */
static volatile uint32_t s_tx_aborted;                                                         /**< 供台架核对的发送超时与 DMA 错误次数。 */

static board_uart_stats_t s_stats;

board_uart_stats_t board_uart_stats(void)
{
    s_stats.tx_aborted = s_tx_aborted;
    return s_stats;
}

/** @brief 停止 USART1 送数请求，并关闭只分配给 TX 的 DMA2 通道。 */
static void tx_stop_dma(void)
{
    USART_FuncCmd(CM_USART1, USART_INT_TX_EMPTY, DISABLE);
    CM_DMA2->CHEN &= ~DMA_CHEN_CHEN_3; /* 保留 ADC2 的 CH0。 */
}

/** @brief 末字节交给 UART 后立即撤销 DMA 请求，UART 自行送完停止位。 */
static void tx_complete_irq(void)
{
    if (DMA_GetTransCompleteStatus(CM_DMA2, DMA_FLAG_TC_CH3) == SET) {
        tx_stop_dma();
        DMA_ClearTransCompleteStatus(CM_DMA2, DMA_FLAG_TC_CH3);
        s_tx_dma_done = true;
        ++s_tx_dma_completed;
    }
}

/**
 * @brief 在主循环或 SysTick 中完成线路收尾，超时也能主动断开发送 DMA。
 * @param[in] now_ms 当前系统毫秒数，使用无符号差判断超时。
 */
void acq_uart_tx_watchdog(uint32_t now_ms)
{
    if (!s_tx_active) {
        return;
    }
    const uint32_t key = os_lock();
    if (s_tx_dma_done && (CM_USART1->SR & USART_FLAG_TX_CPLT) != 0U) {
        s_tx_active = false;
    } else if (DMA_GetErrStatus(CM_DMA2, UART_TX_DMA_ERRORS) != RESET ||
               now_ms - s_tx_started_ms >= UART_TX_TIMEOUT_MS) {
        tx_stop_dma();
        DMA_ClearErrStatus(CM_DMA2, UART_TX_DMA_ERRORS);
        DMA_ClearTransCompleteStatus(CM_DMA2, DMA_FLAG_TC_CH3);
        NVIC_ClearPendingIRQ(INT005_IRQn);
        s_tx_active = false;
        ++s_tx_aborted;
    }
    os_unlock(key);
}

/**
 * @brief 清除 UART 错误并重新装载 RX DMA，解析器由 GAP 事件重新同步。
 * @return 接收 DMA 循环装载成功并开启串口后返回真。
 */
static bool rx_arm(void)
{
    const stc_dma_init_t cfg = {
        .u32SrcAddr = (uint32_t)&CM_USART1->RDR, .u32DestAddr = (uint32_t)s_rx, .u32TransCount = UART_RING, .u32DataWidth = DMA_DATAWIDTH_8BIT, .u32BlockSize = 1U, .u32DestAddrInc = DMA_DEST_ADDR_INC};
    const stc_dma_llp_init_t llp = {.u32State = DMA_LLP_ENABLE, .u32Mode = DMA_LLP_WAIT, .u32Addr = (uint32_t)&s_rx_reload};
    USART_FuncCmd(CM_USART1, USART_RX | USART_INT_RX, DISABLE);
    if (DMA_ChCmd(UART_RX_DMA, DMA_CH1, DISABLE) != LL_OK) {
        return false;
    }
    (void)CM_USART1->RDR;
    USART_ClearStatus(CM_USART1, USART_FLAG_OVERRUN | USART_FLAG_FRAME_ERR | USART_FLAG_PARITY_ERR);
    DMA_ClearErrStatus(UART_RX_DMA, DMA_FLAG_TRANS_ERR_CH1 | DMA_FLAG_REQ_ERR_CH1);
    s_read    = 0U;
    s_seen    = 0U;
    s_pending = 0U;
    /* 目的地址重复计数只有 10 位。每圈装回同一描述符，等待下一次 RI。 */
    s_rx_reload = (stc_dma_llp_descriptor_t){
        .SARx = cfg.u32SrcAddr, .DARx = cfg.u32DestAddr, .DTCTLx = (UART_RING << DMA_DTCTL_CNT_POS) | 1U,
        .LLPx = llp.u32Addr, .CHCTLx = DMA_DATAWIDTH_8BIT | DMA_DEST_ADDR_INC | DMA_LLP_ENABLE};
    __DMB();
    s_checked = sampling_now_us();
    if (DMA_Init(UART_RX_DMA, DMA_CH1, &cfg) != LL_OK ||
        DMA_LlpInit(UART_RX_DMA, DMA_CH1, &llp) != LL_OK ||
        DMA_ChCmd(UART_RX_DMA, DMA_CH1, ENABLE) != LL_OK) {
        return false;
    }
    USART_FuncCmd(CM_USART1, USART_RX | USART_INT_RX, ENABLE);
    return true;
}

/**
 * @brief 配置 PA2/PA3 USART1 的 1 Mbit/s 数据链，RX DMA 持续循环。
 * @return 循环接收已启动为 true。
 */
bool uart6_dma_start(void)
{
    stc_usart_uart_init_t cfg = {0};
    (void)USART_UART_StructInit(&cfg);
    cfg.u32Baudrate = 1000000U;
#if ACQ_SYSCLK_MHZ == 8
    /* PCLK1 降至 8 MHz，8 倍过采样保留 1 Mbit/s 的整数分频。 */
    cfg.u32OverSampleBit = USART_OVER_SAMPLE_8BIT;
#endif
    FCG_Fcg0PeriphClockCmd(FCG0_PERIPH_DMA1 | FCG0_PERIPH_DMA2 | FCG0_PERIPH_AOS, ENABLE);
    FCG_Fcg1PeriphClockCmd(FCG1_PERIPH_USART1, ENABLE);
    GPIO_SetFunc(GPIO_PORT_A, GPIO_PIN_02, GPIO_FUNC_32);
    GPIO_SetFunc(GPIO_PORT_A, GPIO_PIN_03, GPIO_FUNC_33);
    if (USART_UART_Init(CM_USART1, &cfg, NULL) != LL_OK) {
        return false;
    }
    DMA_Cmd(CM_DMA1, ENABLE);
    DMA_Cmd(CM_DMA2, ENABLE);
    AOS_SetTriggerEventSrc(UART_RX_EVENT, EVT_SRC_USART1_RI);
    AOS_SetTriggerEventSrc(AOS_DMA2_3, EVT_SRC_USART1_TI);
    const stc_irq_signin_config_t tx_irq = {
        .enIntSrc = INT_SRC_DMA2_TC3, .enIRQn = INT005_IRQn, .pfnCallback = tx_complete_irq};
    if (INTC_IrqSignIn(&tx_irq) != LL_OK) {
        return false;
    }
    NVIC_ClearPendingIRQ(INT005_IRQn);
    NVIC_SetPriority(INT005_IRQn, 2U);
    NVIC_EnableIRQ(INT005_IRQn);
    DMA_TransCompleteIntCmd(CM_DMA2, DMA_INT_TC_CH3, ENABLE);
    USART_FuncCmd(CM_USART1, USART_TX, ENABLE);
    return rx_arm();
}

/**
 * @brief 消费 DMA 环中的稳定数据；发生错误、覆盖或游标歧义时报告 GAP。
 * @param[out] bytes 调用者持有的输出区。
 * @param[in] capacity 可写容量，建议按主循环预算限制。
 * @param[out] length 成功交付的字节数，非 DATA 时为零。
 * @return 有可用数据、等待或检测到缺口。
 */
uart6_rx_result_t uart6_dma_read(uint8_t *bytes, size_t capacity, size_t *length)
{
    if (length == NULL) {
        return UART6_RX_GAP;
    }
    *length = 0U;
    if (bytes == NULL || capacity == 0U) {
        return UART6_RX_IDLE;
    }
    uint64_t now   = sampling_now_us();
    uint32_t write = (UART_RX_DMA->MONDAR1 - (uint32_t)s_rx) & (UART_RING - 1U);
    uint32_t flags = USART_FLAG_OVERRUN | USART_FLAG_FRAME_ERR | USART_FLAG_PARITY_ERR;
    const uint64_t gap = now - s_checked;
    if (gap > s_stats.max_gap_us) s_stats.max_gap_us = gap > UINT32_MAX ? UINT32_MAX : (uint32_t)gap;
    s_pending += (write - s_seen) & (UART_RING - 1U);
    if ((CM_USART1->SR & flags) != 0U || s_pending >= UART_RING ||
        gap >= UART_RING_US ||
        DMA_GetErrStatus(UART_RX_DMA, DMA_FLAG_TRANS_ERR_CH1 | DMA_FLAG_REQ_ERR_CH1) != RESET) {
        if (gap >= UART_RING_US) ++s_stats.late;
        else ++s_stats.errors;
        (void)rx_arm();
        return UART6_RX_GAP;
    }
    s_seen    = write;
    s_checked = now;
    size_t n  = s_pending < capacity ? s_pending : capacity;
    for (size_t i = 0U; i < n; ++i) {
        bytes[i] = ((volatile uint8_t *)s_rx)[s_read];
        s_read   = (s_read + 1U) & (UART_RING - 1U);
    }
    uint32_t advance = ((UART_RX_DMA->MONDAR1 - (uint32_t)s_rx) - write) & (UART_RING - 1U);
    if (advance + s_pending >= UART_RING || (n != 0U && sampling_now_us() - now >= UART_RING_US)) {
        ++s_stats.errors;
        (void)rx_arm();
        return UART6_RX_GAP;
    }
    s_pending -= (uint32_t)n;
    *length = n;
    return n != 0U ? UART6_RX_DATA : UART6_RX_IDLE;
}

/**
 * @brief 由 CPU 写入首字节起发，其余字节由 USART1 TI 事件驱动 DMA。
 * @param[in] bytes 完整字节序列，调用返回后可复用。
 * @param[in] length 字节数，最大为 H21E_UART_FRAME_MAX。
 * @return DMA 成功受理为 true。上一帧未线排空时返回 false。
 */
bool uart6_dma_send(const uint8_t *bytes, size_t length)
{
    if (bytes == NULL || length == 0U || length > sizeof(s_tx)) {
        return false;
    }
    acq_uart_tx_watchdog(HAL_GetTick());
    if (s_tx_active || (CM_USART1->SR & USART_FLAG_TX_CPLT) == 0U) {
        return false;
    }
    tx_stop_dma();
    if (length > 1U) {
        memcpy(s_tx, bytes + 1U, length - 1U);
        DMA_ClearErrStatus(CM_DMA2, UART_TX_DMA_ERRORS);
        DMA_ClearTransCompleteStatus(CM_DMA2, DMA_FLAG_TC_CH3);
        const stc_dma_init_t cfg = {
            .u32SrcAddr = (uint32_t)s_tx, .u32DestAddr = (uint32_t)&CM_USART1->TDR, .u32DataWidth = DMA_DATAWIDTH_8BIT, .u32BlockSize = 1U, .u32TransCount = (uint32_t)(length - 1U), .u32SrcAddrInc = DMA_SRC_ADDR_INC, .u32IntEn = DMA_INT_ENABLE};
        if (DMA_Init(CM_DMA2, DMA_CH3, &cfg) != LL_OK ||
            dma2_channel(DMA_CH3, ENABLE) != LL_OK) {
            return false;
        }
    }
    const uint32_t key = os_lock();
    s_tx_dma_done      = length == 1U;
    s_tx_started_ms    = HAL_GetTick();
    s_tx_active        = true;
    if (length > 1U) {
        /* TDR 装入移位寄存器时才产生 TI，因此先开请求，再写首字节。 */
        CM_USART1->CR1 |= USART_TX | USART_INT_TX_EMPTY;
    }
    CM_USART1->TDR = bytes[0];
    os_unlock(key);
    return true;
}
