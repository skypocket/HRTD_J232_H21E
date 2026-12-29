/**
 * @file cmt_bus.c
 * @brief CMT2300A CSB、FCSB 和 SDIO 三线 GPIO 时序
 * @details 依赖以 76.8 MHz 运行的 TIM2。采用验证板 PB12 至 PB15 连线和旧台架的保守时序。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "cmt_bus.h"
#include "main.h"
#include "tim.h"

#include <stdbool.h>

enum {
    SCLK_HALF_TICKS    = 77U,
    FIFO_GUARD_TICKS   = 384U,
    REGISTER_READ_BIT  = 0x80U,
    REGISTER_ADDR_MASK = 0x7FU,
    BYTE_BITS          = 8U
};

/**
 * @brief 等待硬件最短相位，TIM2 回绕时无符号差仍保留正确间隔。
 * @param[in] ticks 保持时钟或片选的最少 tick。
 */
static void wait_ticks(uint32_t ticks)
{
    uint32_t start = __HAL_TIM_GET_COUNTER(&htim2);

    while (__HAL_TIM_GET_COUNTER(&htim2) - start < ticks) {
        __NOP();
    }
}

/**
 * @brief 在时钟边沿之间切换数据线方向，输入态由芯片驱动。
 * @param[in] output true 使能 MCU 推挽输出，false 释放总线。
 */
static void set_sdio_output(bool output)
{
    GPIO_InitTypeDef config = {
        .Pin   = RF_SDIO_Pin,
        .Mode  = output ? GPIO_MODE_OUTPUT_PP : GPIO_MODE_INPUT,
        .Pull  = GPIO_NOPULL,
        .Speed = GPIO_SPEED_FREQ_LOW};

    HAL_GPIO_Init(RF_SDIO_GPIO_Port, &config);
}

/**
 * @brief 高位优先发送，读地址的最后一个高电平内释放 SDIO。
 * @param[in] byte 待写数据或地址。
 * @param[in] release 读地址阶段置 true，使芯片可在末位下降沿前取得驱动权。
 */
static void shift_out(uint8_t byte, bool release)
{
    for (unsigned int i = 0U; i < BYTE_BITS; ++i) {
        uint8_t mask = (uint8_t)(REGISTER_READ_BIT >> i);

        GPIO_PinState bit = (byte & mask) != 0U ? GPIO_PIN_SET : GPIO_PIN_RESET;

        HAL_GPIO_WritePin(RF_SDIO_GPIO_Port, RF_SDIO_Pin, bit);
        wait_ticks(SCLK_HALF_TICKS);
        HAL_GPIO_WritePin(RF_SCLK_GPIO_Port, RF_SCLK_Pin, GPIO_PIN_SET);
        wait_ticks(SCLK_HALF_TICKS);
        if (release && i == BYTE_BITS - 1U) {
            set_sdio_output(false);
        }

        HAL_GPIO_WritePin(RF_SCLK_GPIO_Port, RF_SCLK_Pin, GPIO_PIN_RESET);
    }
}

/** @brief 在 SCLK 高电平采样 SDIO，完成后将时钟拉低。 @return 接收字节。 */
static uint8_t shift_in(void)
{
    uint8_t byte = 0U;

    for (unsigned int i = 0U; i < BYTE_BITS; ++i) {
        wait_ticks(SCLK_HALF_TICKS);
        HAL_GPIO_WritePin(RF_SCLK_GPIO_Port, RF_SCLK_Pin, GPIO_PIN_SET);
        wait_ticks(SCLK_HALF_TICKS);
        uint32_t bit = HAL_GPIO_ReadPin(RF_SDIO_GPIO_Port, RF_SDIO_Pin) == GPIO_PIN_SET ? 1U : 0U;

        byte = (uint8_t)(((uint32_t)byte << 1) | bit);
        HAL_GPIO_WritePin(RF_SCLK_GPIO_Port, RF_SCLK_Pin, GPIO_PIN_RESET);
    }

    return byte;
}

/**
 * @brief 撤销 FIFO 片选后操作寄存器，最终撤销 CSB 并释放数据线。
 * @param[in] address CMT2300A 配置寄存器地址，最高位保留。
 * @param[in] value 写入值。
 */
void cmt_bus_write(uint8_t address, uint8_t value)
{
    HAL_GPIO_WritePin(RF_FCSB_GPIO_Port, RF_FCSB_Pin, GPIO_PIN_SET);
    HAL_GPIO_WritePin(RF_SCLK_GPIO_Port, RF_SCLK_Pin, GPIO_PIN_RESET);
    set_sdio_output(true);
    HAL_GPIO_WritePin(RF_CSB_GPIO_Port, RF_CSB_Pin, GPIO_PIN_RESET);
    shift_out(address & REGISTER_ADDR_MASK, false);
    shift_out(value, false);
    wait_ticks(SCLK_HALF_TICKS);
    HAL_GPIO_WritePin(RF_CSB_GPIO_Port, RF_CSB_Pin, GPIO_PIN_SET);
    set_sdio_output(false);
    wait_ticks(SCLK_HALF_TICKS);
}

/**
 * @brief 先确保 FCSB 已撤销，通过读位决定地址后的数据线换向。
 * @param[in] address CMT2300A 配置寄存器地址。
 * @return 芯片输出的数据。
 */
uint8_t cmt_bus_read(uint8_t address)
{
    HAL_GPIO_WritePin(RF_FCSB_GPIO_Port, RF_FCSB_Pin, GPIO_PIN_SET);
    HAL_GPIO_WritePin(RF_SCLK_GPIO_Port, RF_SCLK_Pin, GPIO_PIN_RESET);
    set_sdio_output(true);
    HAL_GPIO_WritePin(RF_CSB_GPIO_Port, RF_CSB_Pin, GPIO_PIN_RESET);
    shift_out(address | REGISTER_READ_BIT, true);
    uint8_t value = shift_in();

    wait_ticks(SCLK_HALF_TICKS);
    HAL_GPIO_WritePin(RF_CSB_GPIO_Port, RF_CSB_Pin, GPIO_PIN_SET);
    wait_ticks(SCLK_HALF_TICKS);
    return value;
}

/**
 * @brief FIFO 每个字节各用一次片选，保留旧台架确认过的片选保护间隔。
 * @param[out] bytes 容量至少为 length。
 * @param[in] length 已根据已接收帧长或 FIFO 状态裁剪至实际可读量。
 */
void cmt_bus_read_fifo(uint8_t *bytes, size_t length)
{
    HAL_GPIO_WritePin(RF_CSB_GPIO_Port, RF_CSB_Pin, GPIO_PIN_SET);
    HAL_GPIO_WritePin(RF_SCLK_GPIO_Port, RF_SCLK_Pin, GPIO_PIN_RESET);
    set_sdio_output(false);

    for (size_t i = 0U; i < length; ++i) {
        HAL_GPIO_WritePin(RF_FCSB_GPIO_Port, RF_FCSB_Pin, GPIO_PIN_RESET);
        wait_ticks(FIFO_GUARD_TICKS);
        bytes[i] = shift_in();
        wait_ticks(FIFO_GUARD_TICKS);
        HAL_GPIO_WritePin(RF_FCSB_GPIO_Port, RF_FCSB_Pin, GPIO_PIN_SET);
        wait_ticks(FIFO_GUARD_TICKS);
    }
}

/**
 * @brief 保持寄存器接口撤销，完成逐字节 FIFO 写入后把 SDIO 恢复为输入。
 * @param[in] bytes 输入区至少有 length 字节。
 * @param[in] length 芯片配置允许的本次写入长度。
 */
void cmt_bus_write_fifo(const uint8_t *bytes, size_t length)
{
    HAL_GPIO_WritePin(RF_CSB_GPIO_Port, RF_CSB_Pin, GPIO_PIN_SET);
    HAL_GPIO_WritePin(RF_SCLK_GPIO_Port, RF_SCLK_Pin, GPIO_PIN_RESET);
    set_sdio_output(true);

    for (size_t i = 0U; i < length; ++i) {
        HAL_GPIO_WritePin(RF_FCSB_GPIO_Port, RF_FCSB_Pin, GPIO_PIN_RESET);
        wait_ticks(FIFO_GUARD_TICKS);
        shift_out(bytes[i], false);
        wait_ticks(FIFO_GUARD_TICKS);
        HAL_GPIO_WritePin(RF_FCSB_GPIO_Port, RF_FCSB_Pin, GPIO_PIN_SET);
        wait_ticks(FIFO_GUARD_TICKS);
    }

    set_sdio_output(false);
}
