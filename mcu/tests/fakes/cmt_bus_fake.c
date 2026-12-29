/**
 * @file cmt_bus_fake.c
 * @brief CMT2300A 主机测试用寄存器、FIFO 与模式替身
 * @details 模拟复位、模式切换、TX_DONE、PKT_OK 和 FIFO 数据，用于验证驱动状态机
 *          和 radio_io 的所有权流转，不模拟真实射频时序与误码。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "cmt2300a.h"

#include <string.h>

/** @brief 测试替身的寄存器、FIFO 和模式状态。 */
static struct {
    uint8_t registers[256];               /**< 寄存器地址对应的模拟值。 */
    uint8_t fifo[CMT2300A_PAYLOAD_BYTES]; /**< 模拟收发 FIFO 的字节副本。 */
    size_t fifo_length;                   /**< FIFO 当前有效字节数。 */
    uint8_t mode;                         /**< 模拟芯片当前工作模式。 */
    bool tx_done;                         /**< 模拟发送完成标志。 */
    bool packet_ok;                       /**< 模拟接收包校验成功标志。 */
    bool fifo_overrun;                    /**< 模拟 FIFO 覆盖标志。 */
    uint32_t resets;                      /**< 测试期间累计复位次数。 */
    uint32_t mode_writes;                 /**< 测试期间累计模式寄存器写入次数。 */
} s_bus;

/**
 * @brief 记录一次寄存器写，并在测试替身中模拟关键硬件状态变化。
 * @param[in] ctx 未使用。
 * @param[in] address 寄存器地址。
 * @param[in] value 写入值。
 */
static void fake_write_reg(void *ctx, uint8_t address, uint8_t value)
{
    (void)ctx;
    s_bus.registers[address] = value;

    switch (address) {
        case 0x60U:
            ++s_bus.mode_writes;
            if (value == 0x40U) {
                s_bus.mode    = 0x03U;
                s_bus.tx_done = true;
            } else if (value == 0x08U) {
                s_bus.mode = 0x05U;
            } else if (value == 0x02U) {
                s_bus.mode = 0x02U;
            } else if (value == 0x10U) {
                s_bus.mode = 0x01U;
            } else {
                /* 未知命令保持状态，用于测试错误路径。 */
            }
            break;
        case 0x6AU:
            if ((value & 0x04U) != 0U) {
                s_bus.tx_done = false;
            }
            break;
        case 0x6BU:
            s_bus.packet_ok = false;
            break;
        case 0x6CU:
            if ((value & 0x03U) != 0U) {
                s_bus.fifo_length = 0U;
            }
            break;
        case 0x7FU:
            s_bus.resets++;
            s_bus.mode      = 0x02U;
            s_bus.tx_done   = false;
            s_bus.packet_ok = false;
            break;
        default:
            break;
    }
}

/**
 * @brief 读取替身寄存器，模式、事件和长度字段由当前模拟状态生成。
 * @param[in] ctx 未使用。
 * @param[in] address 寄存器地址。
 * @return 模拟值。
 */
static uint8_t fake_read_reg(void *ctx, uint8_t address)
{
    (void)ctx;
    switch (address) {
        case 0x61U:
            return s_bus.mode;
        case 0x6AU:
            return s_bus.tx_done ? 0x08U : 0x00U;
        case 0x6DU:
            return s_bus.packet_ok ? 0x01U : 0x00U;
        case 0x6EU: {
            uint8_t flags = 0U;

            if (s_bus.fifo_length != 0U) {
                flags |= 0x20U;
            }
            if (s_bus.fifo_overrun) {
                flags |= 0x08U;
            }
            return flags;
        }
        default:
            return s_bus.registers[address];
    }
}

/**
 * @brief 把测试载荷写入替身 FIFO。
 * @param[in] ctx 未使用。
 * @param[in] src 载荷首地址。
 * @param[in] length 载荷长度。
 */
static void fake_write_fifo(void *ctx, const uint8_t *src, size_t length)
{
    (void)ctx;
    if (length > sizeof(s_bus.fifo)) {
        length = sizeof(s_bus.fifo);
    }

    memcpy(s_bus.fifo, src, length);
    s_bus.fifo_length = length;
}

/**
 * @brief 从替身 FIFO 读取固定 60 字节载荷。
 * @param[in] ctx 未使用。
 * @param[out] dst 目标缓冲。
 * @param[in] length 读取长度。
 */
static void fake_read_fifo(void *ctx, uint8_t *dst, size_t length)
{
    (void)ctx;
    size_t amount = length < sizeof(s_bus.fifo) ? length : sizeof(s_bus.fifo);

    memcpy(dst, s_bus.fifo, amount);
}

/**
 * @brief 主机测试不等待真实时间。
 * @param[in] ctx 未使用。
 * @param[in] us 忽略。
 */
static void fake_delay(void *ctx, uint32_t us)
{
    (void)ctx;
    (void)us;
}

/** @brief 公开给测试的替身操作表。 */
static const cmt_bus_ops_t s_ops = {
    .write_reg  = fake_write_reg,
    .read_reg   = fake_read_reg,
    .write_fifo = fake_write_fifo,
    .read_fifo  = fake_read_fifo,
    .delay_us   = fake_delay};

/**
 * @brief 返回替身总线操作表并清零状态。
 * @return 操作表指针，长度必须覆盖整个程序运行期。
 * @note 每个测试开始前调用，避免上一例的寄存器和 FIFO 残留影响结果。
 */
const cmt_bus_ops_t *fake_cmt_bus_reset(void)
{
    memset(&s_bus, 0, sizeof(s_bus));
    s_bus.mode = 0x02U;
    return &s_ops;
}

/**
 * @brief 让下一次 RX 检查观察到完整包，并准备 60 字节载荷。
 * @param[in] byte 用于填充载荷的字节值。
 */
void fake_cmt_inject_packet(uint8_t byte)
{
    memset(s_bus.fifo, byte, sizeof(s_bus.fifo));
    s_bus.fifo_length = sizeof(s_bus.fifo);
    s_bus.packet_ok   = true;
}

/**
 * @brief 查询替身是否进入 RX 模式。
 * @return 当前模式为 RX 状态值时为 true。
 */
bool fake_cmt_is_rx(void)
{
    return s_bus.mode == 0x05U;
}
