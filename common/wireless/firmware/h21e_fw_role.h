/**
 * @file h21e_fw_role.h
 * @brief HiSpark 固件角色事件泵接口
 * @details 由两个工程分别实现角色逻辑，公共任务负责 UART 调度。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#ifndef H21E_FW_ROLE_H
#define H21E_FW_ROLE_H

#include "h21e_wire.h"

/**
 * @brief 初始化当前固件角色使用的本地硬件和链路状态。
 * @return 初始化成功为 true。
 */
bool h21e_fw_role_start(void);

/**
 * @brief 通知角色 UART 接收流存在缺口。
 * @note 必须在后续字节进入解析器之前调用。
 */
void h21e_fw_role_gap(void);

/**
 * @brief 处理 UART 单字节和对应的采样时刻。
 * @param[in] byte DMA 接收字节。
 * @param[in] now_us 本地单调微秒，窗口基点取完整记录被处理时刻。
 * @param[out] report 产生应答时写入。
 * @return 是否生成一条 UART 应答。
 */
bool h21e_fw_role_byte(uint8_t byte, uint32_t now_us, h21e_record_t *report);

/**
 * @brief 推进窗口与链路事件，按需给 UART 提供一条异步报告。
 * @param[in] now_us 本地单调微秒。
 * @param[out] report 有待报告事件时写入；空指针只允许维护硬件时限，不取报告。
 * @return 有报告可发送时为 true。
 */
bool h21e_fw_role_poll(uint32_t now_us, h21e_record_t *report);

/**
 * @brief 当前角色是否使用 H21E 二进制 UART 协议。
 * @return true 使用二进制记录；false 使用调试 Shell/AT 文本模式。
 * @note 公共入口仅在返回 true 时发送上电 BOOT 记录。Client 调试 Shell 默认返回
 *       false，执行 AT+MODE=1 或 Shell 的 mode data 后切换为 true。
 */
bool h21e_fw_role_use_binary(void);

#if defined(CONFIG_HRTD_J232_ROLE_SERVER)
/**
 * @brief 发布事件以唤醒 Server 角色任务，允许在 GPIO、DMA 或 SDK 回调中调用。
 * @note 事件必须在数据写入相应队列后发布，任务被唤醒后才消费数据。
 */
void h21e_fw_server_notify(void);

/**
 * @brief 在 Server 无待处理工作时允许 SDK 休眠并等待新事件。
 * @param[in] pump_empty 公共任务的待发记录和接收批次均已处理。
 */
void h21e_fw_server_wait(bool pump_empty);

/**
 * @brief 检查并恢复深睡丢失的 UART 原始 DMA 接收通道。
 * @return UART 可继续收发时为 true。失败时任务保留 READY 低电平并重试。
 */
bool h21e_fw_server_restore_io(void);
#endif

#endif
