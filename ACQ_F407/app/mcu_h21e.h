/**
 * @file mcu_h21e.h
 * @brief 采集侧模组 UART 链路和窗口控制
 * @details 由采集主循环驱动，业务任务消费已校验的模组报告。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#ifndef MCU_H21E_H
#define MCU_H21E_H

#include "h21e_wire.h"

typedef struct {
    uint32_t open_after_us;   /**< 模组校验请求后的相对开窗时间。 */
    uint32_t close_after_us;  /**< 模组校验请求后的相对关窗时间。 */
    uint32_t directions;      /**< 扫描、连接接收和连接发送能力位。 */
} mcu_h21e_window_t;

/**
 * @brief 启动持续 RX 并清空 UART 解析状态。
 * @note 在 CubeMX 完成 GPIO 和 USART6 DMA 初始化后，从主线程调用一次。
 */
void mcu_h21e_init(void);

/**
 * @brief 从 DMA 环取出有界字节量，将有效报告发布至主线程队列。
 * @note 与采样和录波同一主线程调用。
 */
void mcu_h21e_step(void);

/**
 * @brief 更新 H21E 的 GPIO 唤醒请求。
 * @param[in] awake 拉高 WAKE 时为 true。释放后不再提交窗口。
 * @note GPIO READY 和 BOOT 校验通过后才允许向模组提交新请求。
 */
void mcu_h21e_wake(bool awake);

/**
 * @brief 提交一条 WINDOW_SET，请求使用本次模组运行期的新 ID。
 * @param[in] window 合法的相对窗口配置。
 * @param[out] window_id 提交至 UART DMA 后写入请求 ID。
 * @return UART DMA 已受理时为 true。开窗能力以 WINDOW_STATE 为准。
 * @note 由持有业务窗口的主线程调用。
 */
bool mcu_h21e_request_window(const mcu_h21e_window_t *window, uint32_t *window_id);

/**
 * @brief 读取队列中最早的一条通过串口完整性校验的模组报告。
 * @param[out] record 接收报告，队列空时不修改。
 * @return 取得报告时为 true。业务正文和紧凑广播仍须完成业务认证。
 */
bool mcu_h21e_take(h21e_record_t *record);

#endif
