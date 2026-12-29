/**
 * @file h21e_bench_addresses.h
 * @brief HRTD-J232 隔离台架的 SLE 地址表
 * @details 地址按 SDK 数组顺序填写。两端必须使用同一份映射，量产按现场配置覆盖。
 * @version 0.1.0
 * @date 2026-12-17
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-17 初版。
 */
#ifndef HRTD_J232_H21E_BENCH_ADDRESSES_H
#define HRTD_J232_H21E_BENCH_ADDRESSES_H

#ifndef HRTD_J232_HUB_ADDRESS
#define HRTD_J232_HUB_ADDRESS {0x02U, 0x4AU, 0x23U, 0x20U, 0x26U, 0x00U} /**< 汇集端。 */
#endif
#ifndef HRTD_J232_NODE_A
#define HRTD_J232_NODE_A {0x02U, 0x4AU, 0x23U, 0x20U, 0x26U, 0x01U} /**< 节点 1。 */
#endif
#ifndef HRTD_J232_NODE_B
#define HRTD_J232_NODE_B {0x02U, 0x4AU, 0x23U, 0x20U, 0x26U, 0x02U} /**< 节点 2。 */
#endif
#ifndef HRTD_J232_NODE_C
#define HRTD_J232_NODE_C {0x02U, 0x4AU, 0x23U, 0x20U, 0x26U, 0x03U} /**< 节点 3。 */
#endif

#endif
