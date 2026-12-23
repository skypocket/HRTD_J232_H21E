/** @file board.c @brief HC32F460 时钟、握手 GPIO 与独立调试口。 */
#include "main.h"
#include "usart.h"
#include "hc32_ll.h"

#include <string.h>

static volatile uint32_t s_ms; /**< SysTick 提供主循环的毫秒唤醒节拍。 */

#if CONFIG_DEBUG_SHELL
enum { DEBUG_RX_CAPACITY = 128U, DEBUG_TX_CAPACITY = 2048U };
static volatile uint8_t s_debug_rx[DEBUG_RX_CAPACITY]; /**< 接收中断写入，Shell 主循环读取。 */
static volatile uint32_t s_debug_rx_head; /**< 主循环独占的下一读取位置。 */
static volatile uint32_t s_debug_rx_tail; /**< 中断发布的下一写入位置。 */
static volatile uint32_t s_debug_rx_bytes; /**< 无接收错误的字节数，供 Keil Watch 核对。 */
static volatile uint32_t s_debug_rx_eol; /**< 收到的 CR 或 LF 字节数，供核对命令终止符。 */
static volatile uint32_t s_debug_rx_errors; /**< USART3 硬件错误事件数。 */
static volatile uint32_t s_debug_rx_dropped; /**< 接收环满时丢弃的字节数。 */
static uint8_t s_debug_tx[DEBUG_TX_CAPACITY]; /**< 主循环独占的调试口环形发送缓冲。 */
static size_t s_debug_head; /**< 下一发送字节的环形偏移。 */
static size_t s_debug_used; /**< 尚未写入 USART3 的排队字节数。 */

/** @brief 及时取走 USART3 字节并入队，错误字节丢弃，命令解析留在主循环。 */
static void debug_rx_irq(void)
{
    const uint32_t flags = CM_USART3->SR;
    const uint32_t errors = flags & (USART_FLAG_OVERRUN | USART_FLAG_FRAME_ERR | USART_FLAG_PARITY_ERR);
    if (errors != 0U) {
        (void)CM_USART3->RDR;
        USART_ClearStatus(CM_USART3, errors);
        ++s_debug_rx_errors;
        return;
    }
    if ((flags & USART_FLAG_RX_FULL) == 0U) {
        return;
    }

    const uint8_t byte = (uint8_t)CM_USART3->RDR;
    ++s_debug_rx_bytes;
    if (byte == '\r' || byte == '\n') {
        ++s_debug_rx_eol;
    }
    const uint32_t tail = s_debug_rx_tail;
    if (tail - s_debug_rx_head == DEBUG_RX_CAPACITY) {
        ++s_debug_rx_dropped;
        return;
    }
    s_debug_rx[tail % DEBUG_RX_CAPACITY] = byte;
    s_debug_rx_tail = tail + 1U;
}

/** @brief 在 USART3 发送寄存器空闲时提交一字节；忙时立即返回。 */
void board_debug_uart_service(void)
{
    if (s_debug_used != 0U && (CM_USART3->SR & USART_FLAG_TX_EMPTY) != 0U) {
        CM_USART3->TDR = s_debug_tx[s_debug_head];
        s_debug_head = (s_debug_head + 1U) % DEBUG_TX_CAPACITY;
        --s_debug_used;
    }
}
#endif

/** @brief 从片内 HRC 产生选定的 HCLK，并配置采样及串口所需的外设时钟。 */
static void clock_init(void)
{
    stc_clock_pll_init_t pll;
#if ACQ_SYSCLK_MHZ == 8
    /* SYSCLK 保持 16 MHz。CPU 和控制总线降频，Timer6 与 ADC 转换保持 16 MHz。 */
    const uint32_t pll_output_mhz = 16U;
    const uint32_t div = CLK_HCLK_DIV2 | CLK_EXCLK_DIV4 | CLK_PCLK0_DIV1 |
                         CLK_PCLK1_DIV2 | CLK_PCLK2_DIV2 | CLK_PCLK3_DIV2 | CLK_PCLK4_DIV2;
#elif ACQ_SYSCLK_MHZ == 16
    const uint32_t pll_output_mhz = ACQ_SYSCLK_MHZ;
    const uint32_t div = CLK_EXCLK_DIV2 | CLK_PCLK0_DIV1 | CLK_PCLK1_DIV1 | CLK_PCLK2_DIV1 |
                         CLK_PCLK3_DIV1 | CLK_PCLK4_DIV1;
#else
    const uint32_t pll_output_mhz = ACQ_SYSCLK_MHZ;
    const uint32_t div = CLK_EXCLK_DIV2 | CLK_PCLK0_DIV2 | CLK_PCLK1_DIV2 | CLK_PCLK2_DIV2 |
                         CLK_PCLK3_DIV2 | CLK_PCLK4_DIV2;
#endif
    LL_PERIPH_WE(LL_PERIPH_ALL);
    SRAM_SetWaitCycle(SRAM_SRAM_ALL, SRAM_WAIT_CYCLE1, SRAM_WAIT_CYCLE1);
    if (EFM_SetWaitCycle(EFM_WAIT_CYCLE3) != LL_OK) {
        Error_Handler();
    }
    if (CLK_HrcCmd(ENABLE) != LL_OK) {
        Error_Handler();
    }
    /* 模板根据 ICG 配置读出 16 或 20 MHz，两个档位统一使用 4 MHz PLL 输入。 */
    SystemCoreClockUpdate();
    if (HRC_VALUE != 16000000UL && HRC_VALUE != 20000000UL) {
        Error_Handler();
    }
    (void)CLK_PLLStructInit(&pll);
    pll.u8PLLState = CLK_PLL_ON;
    pll.PLLCFGR_f.PLLSRC = CLK_PLL_SRC_HRC;
    pll.PLLCFGR_f.PLLM = HRC_VALUE / 4000000UL - 1U;
    pll.PLLCFGR_f.PLLN = 63U;
    /* PLL VCO 固定为标称 256 MHz，通过 P 输出分频选择 SYSCLK。 */
    pll.PLLCFGR_f.PLLP = 256U / pll_output_mhz - 1U;
    pll.PLLCFGR_f.PLLQ = pll.PLLCFGR_f.PLLP;
    pll.PLLCFGR_f.PLLR = pll.PLLCFGR_f.PLLP;
    if (CLK_PLLInit(&pll) != LL_OK) {
        Error_Handler();
    }
#if ACQ_SYSCLK_MHZ == 8
    /* 先切到已锁定的 MPLL，再降低外设总线，最后降低 HCLK。
     * 实板上 PCLK2 未先降频时 HCLK 分频写入无效。PCLK0 仍为 Timer6 提供 16 MHz。
     */
    CLK_SetSysClockSrc(CLK_SYSCLK_SRC_PLL);
    const uint32_t peripheral_clocks = CLK_BUS_EXCLK | CLK_BUS_PCLK0 | CLK_BUS_PCLK1 |
                                       CLK_BUS_PCLK2 | CLK_BUS_PCLK3 | CLK_BUS_PCLK4;
    CLK_SetClockDiv(peripheral_clocks, div & peripheral_clocks);
    CLK_SetClockDiv(CLK_BUS_HCLK, CLK_HCLK_DIV2);
    /* ADC 转换时钟独立取自已锁定的 MPLL/P，保持 16 MHz。 */
    CLK_SetPeriClockSrc(CLK_PERIPHCLK_PLLP);
    if ((CM_CMU->SCFGR & (peripheral_clocks | CLK_BUS_HCLK)) != div ||
        (CM_CMU->PERICKSEL & CMU_PERICKSEL_PERICKSEL) != CLK_PERIPHCLK_PLLP) {
        Error_Handler();
    }
#else
    CM_CMU->SCFGR = div;
    CLK_SetSysClockSrc(CLK_SYSCLK_SRC_PLL);
#endif
    SystemCoreClockUpdate();
    const uint32_t hclk_hz = CLK_GetBusClockFreq(CLK_BUS_HCLK);
    if (hclk_hz != ACQ_SYSCLK_MHZ * 1000000UL || SysTick_Config(hclk_hz / 1000U) != 0U) {
        Error_Handler();
    }
}

/** @brief 先写入安全输出电平，再切换引脚方向。 */
static void output(uint8_t port, uint16_t pin, bool high)
{
    stc_gpio_init_t cfg;
    (void)GPIO_StructInit(&cfg);
    cfg.u16PinDir = PIN_DIR_OUT;
    cfg.u16PinState = high ? PIN_STAT_SET : PIN_STAT_RST;
    (void)GPIO_Init(port, pin, &cfg);
}

/** @brief 配置 WAKE、READY 和复位脚。调试版另启用 LED 和 USART3。 */
void board_init(void)
{
    clock_init();
    FCG_Fcg0PeriphClockCmd(FCG0_PERIPH_DMA2 | FCG0_PERIPH_FCM | FCG0_PERIPH_AES |
                           FCG0_PERIPH_HASH | FCG0_PERIPH_TRNG | FCG0_PERIPH_CRC, DISABLE);
    FCG_Fcg1PeriphClockCmd(FCG_FCG1_PERIPH_MASK, DISABLE);
    FCG_Fcg2PeriphClockCmd(FCG_FCG2_PERIPH_MASK, DISABLE);
    FCG_Fcg3PeriphClockCmd(FCG_FCG3_PERIPH_MASK, DISABLE);
    output(H21E_WAKE_GPIO_Port, H21E_WAKE_Pin, false);
    output(H21E_NRST_GPIO_Port, H21E_NRST_Pin, true);
    stc_gpio_init_t input;
    (void)GPIO_StructInit(&input);
    (void)GPIO_Init(H21E_READY_GPIO_Port, H21E_READY_Pin, &input);
#if CONFIG_DEBUG_SHELL
    output(STATUS_LED_GPIO_Port, STATUS_LED_Pin, false);
    FCG_Fcg1PeriphClockCmd(FCG1_PERIPH_USART3, ENABLE);
    GPIO_SetFunc(GPIO_PORT_C, GPIO_PIN_07, GPIO_FUNC_32);
    GPIO_SetFunc(GPIO_PORT_C, GPIO_PIN_08, GPIO_FUNC_33);
    stc_usart_uart_init_t cfg;
    (void)USART_UART_StructInit(&cfg);
    cfg.u32Baudrate = 115200U;
    if (USART_UART_Init(CM_USART3, &cfg, NULL) != LL_OK) {
        Error_Handler();
    }
    const stc_irq_signin_config_t receive_irq = {
        .enIntSrc = INT_SRC_USART3_RI, .enIRQn = INT003_IRQn, .pfnCallback = debug_rx_irq
    };
    const stc_irq_signin_config_t error_irq = {
        .enIntSrc = INT_SRC_USART3_EI, .enIRQn = INT004_IRQn, .pfnCallback = debug_rx_irq
    };
    if (INTC_IrqSignIn(&receive_irq) != LL_OK || INTC_IrqSignIn(&error_irq) != LL_OK) {
        Error_Handler();
    }
    NVIC_SetPriority(INT003_IRQn, 6U);
    NVIC_SetPriority(INT004_IRQn, 6U);
    NVIC_EnableIRQ(INT003_IRQn);
    NVIC_EnableIRQ(INT004_IRQn);
    USART_FuncCmd(CM_USART3, USART_TX | USART_RX | USART_INT_RX, ENABLE);
#endif
}

/** @brief 定时驱动延时及空闲唤醒，避免依赖调试 UART 时钟。 */
void SysTick_Handler(void)
{
    ++s_ms;
    acq_uart_tx_watchdog(s_ms);
}

/** @brief 取快照，调用方用无符号差处理计数回绕。 */
uint32_t HAL_GetTick(void)
{
    return s_ms;
}

/** @brief 通过节拍等待板级复位脉宽或启动延时。 */
void HAL_Delay(uint32_t ms)
{
    uint32_t start = HAL_GetTick();
    while (HAL_GetTick() - start < ms) {
        __WFI();
    }
}

/** @brief 驱动板级输出，低功耗构建的状态灯脚维持复位高阻。 */
void HAL_GPIO_WritePin(uint8_t port, uint16_t pin, unsigned level)
{
#if ACQ_LOW_POWER
    if (port == STATUS_LED_GPIO_Port && pin == STATUS_LED_Pin) {
        return;
    }
#endif
    if (level != 0U) {
        GPIO_SetPins(port, pin);
    } else {
        GPIO_ResetPins(port, pin);
    }
}

/** @brief 读取 READY 等板级输入电平。 */
unsigned HAL_GPIO_ReadPin(uint8_t port, uint16_t pin)
{
    return GPIO_ReadInputPins(port, pin) != 0U;
}

/** @brief 初始化失败时停机，防止继续执行未校验的板级时序。 */
void Error_Handler(void)
{
    __disable_irq();
    for (;;) {
        __WFI();
    }
}

#if CONFIG_DEBUG_SHELL
uint8_t huart1; /**< 共享 Shell 的兼容参数，实际调试口固定为 USART3。 */

/** @brief 无阻塞读取一个已由 USART3 中断入队的调试字节。 */
int HAL_UART_Receive(uint8_t *port,uint8_t *out,uint16_t n,uint32_t timeout)
{
    (void)port;
    (void)timeout;
    const uint32_t head = s_debug_rx_head;
    if (n != 1U || head == s_debug_rx_tail) {
        return 1;
    }
    *out = s_debug_rx[head % DEBUG_RX_CAPACITY];
    s_debug_rx_head = head + 1U;
    return HAL_OK;
}

/** @brief 整段提交 Shell 文本并尝试发送首字节。队列满时直接返回失败。 */
int HAL_UART_Transmit(uint8_t *port,uint8_t *data,uint16_t n,uint32_t timeout)
{
    (void)port;
    (void)timeout;
    if (n > DEBUG_TX_CAPACITY - s_debug_used) {
        return 1;
    }
    size_t offset = (s_debug_head + s_debug_used) % DEBUG_TX_CAPACITY;
    size_t first = n < DEBUG_TX_CAPACITY - offset ? n : DEBUG_TX_CAPACITY - offset;
    memcpy(&s_debug_tx[offset], data, first);
    memcpy(s_debug_tx, data + first, n - first);
    s_debug_used += n;
    board_debug_uart_service();
    return HAL_OK;
}
#endif
