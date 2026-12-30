/** @file board.c @brief HC32F460 时钟、握手 GPIO 与独立调试口。 */
#include "main.h"
#include "usart.h"
#include "hc32_ll.h"

#include <string.h>

static volatile uint32_t s_ms; /**< SysTick 提供主循环的毫秒唤醒节拍。 */

#if CONFIG_DEBUG_SHELL
enum {
    DEBUG_RX_CAPACITY = 128U,
    DEBUG_TX_CAPACITY = 2048U
};
static volatile uint8_t s_debug_rx[DEBUG_RX_CAPACITY]; /**< 接收中断写入，Shell 主循环读取。 */
static volatile uint32_t s_debug_rx_head;              /**< 主循环独占的下一读取位置。 */
static volatile uint32_t s_debug_rx_tail;              /**< 中断发布的下一写入位置。 */
static volatile uint32_t s_debug_rx_bytes;             /**< 无接收错误的字节数，供 Keil Watch 核对。 */
static volatile uint32_t s_debug_rx_eol;               /**< 收到的 CR 或 LF 字节数，供核对命令终止符。 */
static volatile uint32_t s_debug_rx_errors;            /**< USART3 硬件错误事件数。 */
static volatile uint32_t s_debug_rx_dropped;           /**< 接收环满时丢弃的字节数。 */
static uint8_t s_debug_tx[DEBUG_TX_CAPACITY];          /**< 主循环独占的调试口环形发送缓冲。 */
static size_t s_debug_head;                            /**< 下一发送字节的环形偏移。 */
static size_t s_debug_used;                            /**< 尚未写入 USART3 的排队字节数。 */

/** @brief 及时取走 USART3 字节并入队，错误字节丢弃，命令解析留在主循环。 */
static void debug_rx_irq(void)
{
    const uint32_t flags  = CM_USART3->SR;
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
    s_debug_rx_tail                      = tail + 1U;
}

#if ACQ_BENCH_IDLE || defined(ACQ_POWER_MATRIX)
bool board_debug_uart_idle(void)
{
    return !s_debug_used && s_debug_rx_head == s_debug_rx_tail;
}
#endif

/** @brief 在 USART3 发送寄存器空闲时提交一字节；忙时立即返回。 */
void board_debug_uart_service(void)
{
    if (s_debug_used != 0U && (CM_USART3->SR & USART_FLAG_TX_EMPTY) != 0U) {
        CM_USART3->TDR = s_debug_tx[s_debug_head];
        s_debug_head   = (s_debug_head + 1U) % DEBUG_TX_CAPACITY;
        --s_debug_used;
    }
}
#endif

_Static_assert(XTAL_VALUE == 8000000UL, "HC32F460 board requires an 8 MHz crystal");

/** @brief 启动 PH0、PH1 之间的无源晶体。DDL 按循环次数等待，超时后再限时检查稳定标志。 */
static void start_xtal(void)
{
    const stc_clock_xtal_init_t xtal = {
        .u8State      = CLK_XTAL_ON,
        .u8Drv        = CLK_XTAL_DRV_ULOW,
        .u8Mode       = CLK_XTAL_MD_OSC,
        .u8SuperDrv   = CLK_XTAL_SUPDRV_ON,
        .u8StableTime = CLK_XTAL_STB_16MS,
    };
    const int32_t result = CLK_XtalInit(&xtal);
    if (result != LL_OK && result != LL_ERR_TIMEOUT) Error_Handler();
    for (uint32_t i = 0U; i < 50U; ++i) {
        if (CLK_GetStableStatus(CLK_STB_FLAG_XTAL) == SET) return;
        DDL_DelayMS(1U);
    }
    Error_Handler();
}

bool board_clock_xtal_ready(void)
{
    return (CM_CMU->CKSWR & CMU_CKSWR_CKSW) == CLK_SYSCLK_SRC_PLL &&
           ((CM_CMU->PLLCFGR & CMU_PLLCFGR_PLLSRC) >> CMU_PLLCFGR_PLLSRC_POS) == CLK_PLL_SRC_XTAL &&
           CLK_GetStableStatus(CLK_STB_FLAG_XTAL) == SET && CLK_GetStableStatus(CLK_STB_FLAG_PLL) == SET;
}

unsigned board_hclk_mhz(void)
{
    return HCLK_VALUE / 1000000UL;
}

#if ACQ_BENCH_BOOST
bool board_clock_idle(void)
{
    return (CM_USART1->SR & USART_FLAG_TX_CPLT) && (CM_USART3->SR & USART_FLAG_TX_CPLT);
}

/** @brief 仅在采样定时器停下、串口发完且中断锁定时调用。DDL 按 RM 4.8.2 门控并恢复外设。
 * SystemCoreClock 在该 DDL 表示 SYSCLK，HCLK_VALUE 再读取实际分频。 */
void board_clock_switch(bool high)
{
    const uint32_t div = high ? CLK_HCLK_DIV1 : CLK_HCLK_DIV4;
    const uint32_t saved = CM_CMU->SCFGR & ~CLK_BUS_HCLK;
    SysTick->CTRL = 0U;
    CLK_SetClockDiv(CLK_BUS_HCLK, div);
    __DSB();
    __ISB();
    if (CM_CMU->SCFGR != (saved | div) || board_hclk_mhz() != (high ? 32U : 8U)) Error_Handler();
    SysTick->LOAD = HCLK_VALUE / 1000U - 1U;
    SysTick->VAL = 0U;
    SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_TICKINT_Msk | SysTick_CTRL_ENABLE_Msk;
}
#endif

#if defined(ACQ_POWER_MATRIX)
#include "power_matrix.h"
#else
/** @brief 由外部 8 MHz 晶体驱动 MPLL，保持采样定时器、ADC 和串口的原有分频。 */
static void clock_init(void)
{
    stc_clock_pll_init_t pll = {0};
#if ACQ_BENCH_BOOST
    const uint32_t pll_output_mhz = 32U;
    const uint32_t div = CLK_HCLK_DIV4 | CLK_EXCLK_DIV8 | CLK_PCLK0_DIV2 |
                         CLK_PCLK1_DIV4 | CLK_PCLK2_DIV4 | CLK_PCLK3_DIV4 | CLK_PCLK4_DIV4;
#elif ACQ_SYSCLK_MHZ == 8
    /* SYSCLK 保持 16 MHz。CPU 和控制总线降频，Timer6 保持 16 MHz。 */
    const uint32_t pll_output_mhz = 16U;
    const uint32_t div            = CLK_HCLK_DIV2 | CLK_EXCLK_DIV4 | CLK_PCLK0_DIV1 |
                                    CLK_PCLK1_DIV2 | CLK_PCLK2_DIV2 | CLK_PCLK3_DIV2 | CLK_PCLK4_DIV2;
#elif ACQ_SYSCLK_MHZ == 16
    const uint32_t pll_output_mhz = ACQ_SYSCLK_MHZ;
    const uint32_t div            = CLK_EXCLK_DIV2 | CLK_PCLK0_DIV1 | CLK_PCLK1_DIV1 | CLK_PCLK2_DIV1 |
                                    CLK_PCLK3_DIV1 | CLK_PCLK4_DIV1;
#else
    const uint32_t pll_output_mhz = ACQ_SYSCLK_MHZ;
    const uint32_t div            = CLK_EXCLK_DIV2 | CLK_PCLK0_DIV2 | CLK_PCLK1_DIV2 | CLK_PCLK2_DIV2 |
                                    CLK_PCLK3_DIV2 | CLK_PCLK4_DIV2;
#endif
    LL_PERIPH_WE(LL_PERIPH_ALL);
    SRAM_SetWaitCycle(SRAM_SRAM_ALL, SRAM_WAIT_CYCLE1, SRAM_WAIT_CYCLE1);
#if defined(ACQ_DMA_FAST_RAM)
    /* RM Rev1.71 表 8-1。只缩短 DMA 描述符所在 SRAM1/2 的访问等待，SRAM3 仍为 1。 */
    _Static_assert(ACQ_SYSCLK_MHZ == 32 && ACQ_BENCH_IDLE, "SRAM12 timing is qualified on the 32 MHz idle bench");
    SRAM_SetWaitCycle(SRAM_SRAM12, SRAM_WAIT_CYCLE0, SRAM_WAIT_CYCLE0);
    if (CM_SRAMC->WTCR & (SRAMC_WTCR_SRAM12_RWT | SRAMC_WTCR_SRAM12_WWT)) Error_Handler();
#endif
    if (EFM_SetWaitCycle(EFM_WAIT_CYCLE3) != LL_OK) {
        Error_Handler();
    }
#if defined(ACQ_BENCH_CACHE) && ACQ_BENCH_CACHE
    /* 只用于降频台架对照，保持 Flash 等待周期不变。 */
    EFM_CacheCmd(ENABLE);
    __DSB();
    __ISB();
    if (!(CM_EFM->FRMC & EFM_FRMC_CACHE)) Error_Handler();
#endif
    SystemCoreClockUpdate();
    start_xtal();
    (void)CLK_PLLStructInit(&pll);
    pll.u8PLLState       = CLK_PLL_ON;
    pll.PLLCFGR_f.PLLSRC = CLK_PLL_SRC_XTAL;
    pll.PLLCFGR_f.PLLM   = 2U - 1U; /* XTAL 8 MHz / 2 = 4 MHz。 */
    pll.PLLCFGR_f.PLLN   = 63U;
    /* PLL VCO 固定为标称 256 MHz，通过 P 输出分频选择 SYSCLK。 */
    pll.PLLCFGR_f.PLLP = 256U / pll_output_mhz - 1U;
#if ACQ_ADC_FAST
    /* 256 MHz / 5 = 51.2 MHz，供 ADC 独立转换。 */
    pll.PLLCFGR_f.PLLQ = 5U - 1U;
#else
    pll.PLLCFGR_f.PLLQ = pll.PLLCFGR_f.PLLP;
#endif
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
    CLK_SetClockDiv(CLK_BUS_HCLK, div & CLK_BUS_HCLK);
    if ((CM_CMU->SCFGR & (peripheral_clocks | CLK_BUS_HCLK)) != div) {
        Error_Handler();
    }
#else
    CM_CMU->SCFGR = div;
    CLK_SetSysClockSrc(CLK_SYSCLK_SRC_PLL);
#endif
#if ACQ_ADC_FAST
    /* 四档均用 PLLQ 驱动 ADC，64 MHz 档的 Timer6 对 PCLK0 再二分频。 */
    CLK_SetPeriClockSrc(CLK_PERIPHCLK_PLLQ);
    if ((CM_CMU->PERICKSEL & CMU_PERICKSEL_PERICKSEL) != CLK_PERIPHCLK_PLLQ ||
        CLK_GetBusClockFreq(CLK_BUS_PCLK0) != (ACQ_SYSCLK_MHZ == 64 ? 32000000UL : 16000000UL) ||
        (CM_CMU->SCFGR & CLK_BUS_PCLK4) != (div & CLK_BUS_PCLK4)) {
        Error_Handler();
    }
#elif ACQ_SYSCLK_MHZ == 8
    /* 低速采样且 HCLK 为 8 MHz 时，保留原来的 16 MHz ADC 转换时钟。 */
    CLK_SetPeriClockSrc(CLK_PERIPHCLK_PLLP);
    if ((CM_CMU->PERICKSEL & CMU_PERICKSEL_PERICKSEL) != CLK_PERIPHCLK_PLLP) {
        Error_Handler();
    }
#endif
    SystemCoreClockUpdate();
    /* OTA 引导器救援串口使用 HRC。确认切换成功后才关闭 HRC。 */
    if (!board_clock_xtal_ready() || CLK_HrcCmd(DISABLE) != LL_OK) Error_Handler();
    const uint32_t hclk_hz = CLK_GetBusClockFreq(CLK_BUS_HCLK);
    if (hclk_hz != ACQ_SYSCLK_MHZ * 1000000UL || SysTick_Config(hclk_hz / 1000U) != 0U) {
        Error_Handler();
    }
}

#endif

/**
 * @brief 先写入安全输出电平，再切换引脚方向。
 * @param[in] port 端口号，初始化时调用。
 * @param[in] pin 该端口的引脚掩码。
 * @param[in] high 输出使能时采用的初始电平。
 */
static void output(uint8_t port, uint16_t pin, bool high)
{
    stc_gpio_init_t cfg = {0};
    (void)GPIO_StructInit(&cfg);
    cfg.u16PinDir   = PIN_DIR_OUT;
    cfg.u16PinState = high ? PIN_STAT_SET : PIN_STAT_RST;
    (void)GPIO_Init(port, pin, &cfg);
}

/** @brief 配置 WAKE、READY 和复位脚。调试版另启用 LED 和 USART3。 */
void board_init(void)
{
#if defined(ACQ_POWER_MATRIX)
    power_clock_init();
    FCG_Fcg0PeriphClockCmd(FCG0_PERIPH_DMA1 | FCG0_PERIPH_AOS, DISABLE);
#else
    clock_init();
#endif
    FCG_Fcg0PeriphClockCmd(FCG0_PERIPH_DMA2 | FCG0_PERIPH_FCM | FCG0_PERIPH_AES |
                               FCG0_PERIPH_HASH | FCG0_PERIPH_TRNG | FCG0_PERIPH_CRC,
                           DISABLE);
    FCG_Fcg1PeriphClockCmd(FCG_FCG1_PERIPH_MASK, DISABLE);
    FCG_Fcg2PeriphClockCmd(FCG_FCG2_PERIPH_MASK, DISABLE);
    FCG_Fcg3PeriphClockCmd(FCG_FCG3_PERIPH_MASK, DISABLE);
    output(H21E_WAKE_GPIO_Port, H21E_WAKE_Pin, false);
    output(H21E_NRST_GPIO_Port, H21E_NRST_Pin, true);
    stc_gpio_init_t input = {0};
    (void)GPIO_StructInit(&input);
    (void)GPIO_Init(H21E_READY_GPIO_Port, H21E_READY_Pin, &input);
#if CONFIG_DEBUG_SHELL
    output(STATUS_LED_GPIO_Port, STATUS_LED_Pin, false);
#if defined(ACQ_POWER_MATRIX)
    if (s_power_mode != PM_APP && s_power_mode != PM_APP_SLEEP && s_power_mode != PM_UART) power_run();
#endif
    FCG_Fcg1PeriphClockCmd(FCG1_PERIPH_USART3, ENABLE);
    GPIO_SetFunc(GPIO_PORT_C, GPIO_PIN_07, GPIO_FUNC_32);
    GPIO_SetFunc(GPIO_PORT_C, GPIO_PIN_08, GPIO_FUNC_33);
    stc_usart_uart_init_t cfg = {0};
    (void)USART_UART_StructInit(&cfg);
    cfg.u32Baudrate = 115200U;
    if (USART_UART_Init(CM_USART3, &cfg, NULL) != LL_OK) {
        Error_Handler();
    }
    const stc_irq_signin_config_t receive_irq = {
        .enIntSrc = INT_SRC_USART3_RI, .enIRQn = INT003_IRQn, .pfnCallback = debug_rx_irq};
    const stc_irq_signin_config_t error_irq = {
        .enIntSrc = INT_SRC_USART3_EI, .enIRQn = INT004_IRQn, .pfnCallback = debug_rx_irq};
    if (INTC_IrqSignIn(&receive_irq) != LL_OK || INTC_IrqSignIn(&error_irq) != LL_OK) {
        Error_Handler();
    }
    NVIC_SetPriority(INT003_IRQn, 6U);
    NVIC_SetPriority(INT004_IRQn, 6U);
    NVIC_EnableIRQ(INT003_IRQn);
    NVIC_EnableIRQ(INT004_IRQn);
    USART_FuncCmd(CM_USART3, USART_TX | USART_RX | USART_INT_RX, ENABLE);
#if defined(ACQ_POWER_MATRIX)
    power_run();
#endif
#endif
}

/** @brief 定时驱动延时及空闲唤醒，避免依赖调试 UART 时钟。 */
void SysTick_Handler(void)
{
    ++s_ms;
#if defined(ACQ_POWER_MATRIX)
    power_tick();
#endif
    acq_uart_tx_watchdog(s_ms);
}

/**
 * @brief 取快照，调用方用无符号差处理计数回绕。
 * @return 启动以来的毫秒数，允许 32 位回绕。
 */
uint32_t HAL_GetTick(void)
{
    return s_ms;
}

/**
 * @brief 通过节拍等待板级复位脉宽或启动延时。
 * @param[in] ms 毫秒数。
 */
void HAL_Delay(uint32_t ms)
{
    uint32_t start = HAL_GetTick();
    while (HAL_GetTick() - start < ms) {
        __WFI();
    }
}

/**
 * @brief 驱动板级输出，低功耗构建的状态灯脚维持复位高阻。
 * @param[in] port 板级端口号。
 * @param[in] pin 输出引脚掩码。
 * @param[in] level 零为低电平，非零为高电平。
 */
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

/**
 * @brief 读取 READY 等板级输入电平。
 * @param[in] port 模组就绪脚的端口。
 * @param[in] pin 模组就绪脚的掩码。
 * @return 模拟输入电平。
 * @return 电平为高时返回非零值。
 */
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
/**
 * @brief 无阻塞读取一个已由 USART3 中断入队的调试字节。
 * @param[out] out 本次调用借用的非空单字节缓冲。
 * @return 有数据时写入并返回真，否则不改写输出。
 */
bool board_debug_read(uint8_t *out)
{
    const uint32_t head = s_debug_rx_head;
    if (out == NULL || head == s_debug_rx_tail) {
        return false;
    }
    *out            = s_debug_rx[head % DEBUG_RX_CAPACITY];
    s_debug_rx_head = head + 1U;
    return true;
}

/**
 * @brief 整段提交 Shell 文本并尝试发送首字节。队列满时直接返回失败。
 * @param[in] data 非空字节区，提交后可立即复用。
 * @param[in] length 文本字节数。
 * @return 已复制到队列时为真。空间不足不入队，调用者可重试。
 */
bool board_debug_write(const uint8_t *data, size_t length)
{
    if (data == NULL || length > DEBUG_TX_CAPACITY - s_debug_used) {
        return false;
    }
    size_t offset = (s_debug_head + s_debug_used) % DEBUG_TX_CAPACITY;
    size_t first  = length < DEBUG_TX_CAPACITY - offset ? length : DEBUG_TX_CAPACITY - offset;
    memcpy(&s_debug_tx[offset], data, first);
    memcpy(s_debug_tx, data + first, length - first);
    s_debug_used += length;
    board_debug_uart_service();
    return true;
}
#endif
