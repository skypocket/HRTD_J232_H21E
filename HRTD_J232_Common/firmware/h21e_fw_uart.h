/**
 * @file h21e_fw_uart.h
 * @brief Hi2821E UART DMA 台架适配
 * @details 应用任务拥有组包和发送队列，SDK 回调只发布字节和状态。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#ifndef H21E_FW_UART_H
#define H21E_FW_UART_H

#include "h21e_wire.h"

/**
 * @brief 初始化 UART0 并注册当前角色的接收回调。
 * @return SDK 初始化及接收回调注册成功为 true。
 * @note 由角色任务在上电或 Server 深睡恢复时调用。
 */
bool h21e_fw_uart_start(void);

#if defined(CONFIG_HRTD_J232_ROLE_SERVER)
/**
 * @brief 核对串口发送移位器、FIFO、DMA 回调及软件接收环均无待处理工作。
 * @return UART 可以让渡给休眠流程时为 true。
 */
bool h21e_fw_uart_can_sleep(void);
#endif

/**
 * @brief 从中断队列复制一批字节。
 * @param[out] out 调用者的批次缓冲。
 * @param[in] capacity 最多取出的字节数。
 * @param[out] gap 当前批次之前是否发生流缺口。
 * @return 交付字节数，由单个角色任务调用。
 */
size_t h21e_fw_uart_take(uint8_t *out, size_t capacity, bool *gap);

/**
 * @brief 把一条完整 UART 记录交给 DMA，发送缓冲由本模块持有。
 * @param[in] record 非空且长度不超过协议上限。
 * @retval true 当前记录已交给 DMA。
 * @retval false 当前线路忙或发送提交失败，可由任务稍后重试。
 */
bool h21e_fw_uart_send(const h21e_record_t *record);

/**
 * @brief 发送一段原始文本，绕过 H21E UART 记录封装。
 * @param[in] text 待发送文本。
 * @param[in] length 字节数，不超过本模块的发送缓冲。
 * @retval true 文本已交给 DMA。
 * @retval false 参数非法、长度超限或 UART 持续繁忙。
 * @note 仅供 Client 调试 Shell/AT 使用；调用会等待上一笔 DMA 完成，最长约 100 ms。
 *       正常 H21E 二进制协议仍使用 h21e_fw_uart_send()。
 */
bool h21e_fw_uart_send_text(const char *text, size_t length);

/**
 * @brief 再次把本模块的 UART 属性写入硬件。
 * @retval true 属性写入成功。
 * @retval false SDK 拒绝属性。
 * @note 用于角色/SLE 初始化后重新确认波特率，避免后续初始化覆盖。
 */
bool h21e_fw_uart_apply_attr(void);

#endif
