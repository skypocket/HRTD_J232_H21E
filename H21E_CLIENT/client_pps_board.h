/**
 * @file client_pps_board.h
 * @brief HD-H2x-40x 测试底板的 Client PPS 输出绑定
 * @details PPS 使用 GPIO23（J3.3）软件输出，D5 状态灯独立使用 GPIO31。
 * @version 0.1.0
 * @date 2026-12-17
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-17 初版。
 */
#ifndef HRTD_J232_CLIENT_PPS_BOARD_H
#define HRTD_J232_CLIENT_PPS_BOARD_H

#include "hd21e_pps.h"

/**
 * @brief 初始化底板低电平输出并绑定软件 PPS 回调。
 * @param[out] pps 非空输出，由 Client 任务持有至关机。
 * @return OK 已进入空闲低电平；EINVAL 参数为空；EIO SDK 外设初始化失败。
 * @note 角色任务启动时调用一次。初始化失败时保留 GPIO 低电平配置。
 */
status_t client_pps_board_init(hd21e_pps_t *pps);

/**
 * @brief 按当前 TCXO 时间驱动 GPIO23 的 PPS 电平。
 * @param[in] pps 非空 PPS 状态机。
 * @param[in] now_us 当前 TCXO 单调微秒。
 * @note 在 1 s 周期内输出 width_us 高电平；非 RUNNING 状态保持低电平。
 *       由 Client 主循环每个轮询周期调用。
 */
void client_pps_board_pps_update(const hd21e_pps_t *pps, uint64_t now_us);

/**
 * @brief 用底板红色 LED 指示 Client 链路状态。
 * @param[in] link_online 是否至少有一个节点连接并订阅完成。
 * @param[in] now_us 当前 TCXO 单调微秒。
 * @note D5 使用 GPIO31。无节点在线时亮灭各 125 ms，至少一个节点在线时亮灭各 500 ms。
 *       切换模式从亮相重新计时，更新过程不阻塞角色任务。
 */
void client_pps_board_led_update(bool link_online, uint64_t now_us);

#endif
