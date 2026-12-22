/**
 * @file cmt_bus.h
 * @brief F407 到 CMT2300A 的 GPIO 三线总线
 * @details 时序沿用已有项目验证路径。由无线工作单元独占 PB12 至 PB15。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#ifndef CMT_BUS_H
#define CMT_BUS_H

#include <stddef.h>
#include <stdint.h>

/**
 * @brief 通过 CSB 写入 7 位寄存器地址和数据。
 * @param[in] address CMT2300A 配置寄存器地址，最高位保留。
 * @param[in] value 写入值。
 * @note CubeMX GPIO 初始化和 sampling_init 完成后由无线工作单元调用，不可在 IRQ 调用。
 */
void cmt_bus_write(uint8_t address, uint8_t value);

/**
 * @brief 在地址阶段末位释放 SDIO，再读取寄存器。
 * @param[in] address CMT2300A 配置寄存器地址。
 * @return 芯片输出的数据。
 * @note 调用约束与 cmt_bus_write 相同。
 */
uint8_t cmt_bus_read(uint8_t address);

/**
 * @brief 以 FCSB 逐字节选通，读出调用者确认可用的 FIFO 字节。
 * @param[out] bytes 容量至少为 length。
 * @param[in] length 已根据已接收帧长或 FIFO 状态裁剪至实际可读量。
 * @note 仅无线工作单元调用。操作结束后 SDIO 保持输入。
 */
void cmt_bus_read_fifo(uint8_t *bytes, size_t length);

/**
 * @brief 以 FCSB 逐字节选通，提交不超过可用 FIFO 容量的数据。
 * @param[in] bytes 输入区至少有 length 字节。
 * @param[in] length 芯片配置允许的本次写入长度。
 * @note 仅无线工作单元调用。调用方负责切换 FIFO 方向和射频状态。
 */
void cmt_bus_write_fifo(const uint8_t *bytes, size_t length);

#endif
