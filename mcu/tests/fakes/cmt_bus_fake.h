/**
 * @file cmt_bus_fake.h
 * @brief CMT2300A 主机测试替身接口
 * @details 供 tests 目录内的用例注入载荷和检查 RX 状态，不进入固件构建。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#ifndef CMT_BUS_FAKE_H
#define CMT_BUS_FAKE_H

#include "cmt2300a.h"

/**
 * @brief 重置替身状态并返回操作表。
 * @return 操作表指针。
 */
const cmt_bus_ops_t *fake_cmt_bus_reset(void);

/**
 * @brief 注入一个可被驱动读取的完整接收包。
 * @param[in] byte 填充载荷的字节值。
 */
void fake_cmt_inject_packet(uint8_t byte);

/**
 * @brief 查询替身当前是否处于 RX 模式。
 * @return RX 状态为 true。
 */
bool fake_cmt_is_rx(void);

#endif
