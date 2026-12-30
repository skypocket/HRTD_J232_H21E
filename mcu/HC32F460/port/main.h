/** @file main.h @brief HC32 验证板定义及现有采集应用的最小硬件适配。 */
#ifndef ACQ_HC32_MAIN_H
#define ACQ_HC32_MAIN_H
#include "hc32f460keta.h"
#include "adc_config.h"
#include <stdbool.h>
#ifndef ACQ_LOW_POWER
#define ACQ_LOW_POWER 0
#endif
#ifndef ACQ_SYSCLK_MHZ
#define ACQ_SYSCLK_MHZ 64 /**< 标称 CPU HCLK，支持 64、32、16、8 MHz。 */
#endif
#if ACQ_SYSCLK_MHZ != 64 && ACQ_SYSCLK_MHZ != 32 && ACQ_SYSCLK_MHZ != 16 && ACQ_SYSCLK_MHZ != 8
#error "ACQ_SYSCLK_MHZ must be 64, 32, 16, or 8"
#endif
#ifndef ACQ_BENCH_IDLE
#define ACQ_BENCH_IDLE 0
#endif
#if ACQ_BENCH_IDLE && ((ACQ_SYSCLK_MHZ != 16 && ACQ_SYSCLK_MHZ != 32 && ACQ_SYSCLK_MHZ != 64) || ACQ_ADC_RATE_HZ != 1000000 || \
                       !ACQ_BENCH_CACHE || ACQ_LOW_POWER || ACQ_OTA || ACQ_BENCH_BOOST)
#error "Idle is for the fixed 16/32/64 MHz cached 1 MS/s Debug bench only"
#endif
#ifndef ACQ_BENCH_BOOST
#define ACQ_BENCH_BOOST 0
#endif
#if ACQ_BENCH_BOOST
#if ACQ_SYSCLK_MHZ != 8 || ACQ_ADC_RATE_HZ != 125000 || !ACQ_BENCH_CACHE || ACQ_LOW_POWER || ACQ_OTA
#error "Boost is for the 8 MHz cached Debug bench at 125 kS/s only"
#endif
bool board_clock_idle(void);
void board_clock_switch(bool high);
#endif
unsigned board_hclk_mhz(void);
#if ACQ_LOW_POWER
#define CONFIG_DEBUG_SHELL 0
#else
#define CONFIG_DEBUG_SHELL 1
#endif
#define CONFIG_TEST_WIRED_PPS 1
#define H21E_WAKE_GPIO_Port   2U
#define H21E_WAKE_Pin         (1U << 2)
#define H21E_READY_GPIO_Port  2U
#define H21E_READY_Pin        (1U << 3)
#define H21E_NRST_GPIO_Port   1U
#define H21E_NRST_Pin         (1U << 10)
#define STATUS_LED_GPIO_Port  2U
#define STATUS_LED_Pin        (1U << 13)
#define GPIO_PIN_SET          1U
#define GPIO_PIN_RESET        0U
/** @brief 初始化板级时钟及业务引脚，返回后才启动采集。 */
void board_init(void);
/** @brief 读取 CMU 的系统时钟选择、MPLL 输入源及两级稳定标志。 */
bool board_clock_xtal_ready(void);
/** @brief 主循环读取 USART1 接收轮询的最大间隔和丢流次数。 */
typedef struct {
    uint32_t max_gap_us;
    uint32_t late;
    uint32_t errors;
    uint32_t tx_aborted;
} board_uart_stats_t;
board_uart_stats_t board_uart_stats(void);
#if CONFIG_DEBUG_SHELL
/** @brief 推进 USART3 调试应答，每次最多提交一个字节到硬件。 */
void board_debug_uart_service(void);
#if defined(ACQ_POWER_MATRIX)
bool board_power_idle(void);
#endif
#if ACQ_BENCH_IDLE || defined(ACQ_POWER_MATRIX)
bool board_debug_uart_idle(void);
#endif
#endif
/** @brief 关闭中断并停机，保留故障现场供调试器定位初始化错误。 */
void Error_Handler(void);
/**
 * @brief 对板级数字输出执行原子置位或复位。
 * @param[in] port 板级端口号。
 * @param[in] pin 输出引脚掩码。
 * @param[in] level 零为低电平，非零为高电平。
 */
void HAL_GPIO_WritePin(uint8_t port, uint16_t pin, unsigned level);
/**
 * @brief 读取指定单个板级数字引脚。
 * @param[in] port 模组就绪脚的端口。
 * @param[in] pin 模组就绪脚的掩码。
 * @return 模拟输入电平。
 * @return 电平为高时返回非零值。
 */
unsigned HAL_GPIO_ReadPin(uint8_t port, uint16_t pin);
/**
 * @brief 取得启动后的毫秒计数，允许自然回绕。
 * @return 启动以来的毫秒数，允许 32 位回绕。
 */
uint32_t HAL_GetTick(void);
/**
 * @brief 等待指定毫秒数，仅用于初始化及已有设备接口。
 * @param[in] ms 毫秒数。
 */
void HAL_Delay(uint32_t ms);
#endif
