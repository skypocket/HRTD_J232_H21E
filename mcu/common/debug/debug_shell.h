/**
 * @file debug_shell.h
 * @brief F407 台架调试串口命令行
 * @details 提供一个不依赖 RTOS、动态内存和第三方库的轻量命令框架。输入由板级
 *          UART 中断逐字节送入，解析和命令执行在主循环中按预算进行。默认由
 *          CONFIG_DEBUG_SHELL 控制是否编入产品构建。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#ifndef DEBUG_SHELL_H
#define DEBUG_SHELL_H

#include "device/status.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifndef CONFIG_DEBUG_SHELL
#define CONFIG_DEBUG_SHELL 0
#endif

/** @brief 输入和输出缓存的固定容量，设计允许 256 字节行缓冲。 */
enum {
    DEBUG_SHELL_LINE_MAX = 256U,
    DEBUG_SHELL_RX_DEPTH = 256U
};

/** @brief 命令执行上下文，由板级提供输出和状态查询。 */
typedef struct {
    void *ctx; /**< 原样传给回调的上下文。 */
    /**
     * @brief 把一段文本交给输出设备。
     * @param[in] ctx 绑定的上下文。
     * @param[in] data 待输出字节，允许分段。
     * @param[in] len 字节数。
     * @note 回调应尽量非阻塞；Shell 不保留 data 指针。
     */
    void (*write)(void *ctx, const uint8_t *data, size_t len);
    /**
     * @brief 把当前系统状态格式化为文本。
     * @param[in] ctx 绑定的上下文。
     * @param[out] out 输出缓冲。
     * @param[in] capacity 缓冲字节数，函数不得越界写入。
     * @note 可为空；为空时 status 命令报告不可用。
     */
    void (*status)(void *ctx, char *out, size_t capacity);
    /**
     * @brief 台架触发一条 H21E 业务测试帧。
     * @param[in] ctx 绑定的上下文。
     * @return OK 表示窗口和消息已受理；其它状态由 Shell 打印。
     * @note 可为空；当前验证构建将其绑定到 radio_io 的 H21E 发送路径。
     */
    status_t (*h21e_send)(void *ctx);
    void (*record)(bool trigger, char *out, size_t capacity); /**< 台架软触发或查询当前录波。 */
} debug_shell_bindings_t;

/** @brief Shell 运行状态。 */
typedef struct {
    debug_shell_bindings_t bindings;      /**< Shell 按值持有的回调表；ctx 仍由调用者持有。 */
    uint8_t rx[DEBUG_SHELL_RX_DEPTH];     /**< UART 中断写入的环形输入。 */
    uint16_t rx_head;                     /**< 下一读取位置。 */
    uint16_t rx_used;                     /**< 已有字节数。 */
    char line[DEBUG_SHELL_LINE_MAX + 1U]; /**< 当前输入行。 */
    uint16_t line_length;                 /**< 当前行有效字节数。 */
    bool line_overflow;                   /**< 当前行超长，等待换行后丢弃。 */
    bool previous_cr;                     /**< 上一字节是否为回车，抑制 CRLF 双换行。 */
    uint32_t commands;                    /**< 已执行命令数。 */
    uint32_t invalid;                     /**< 未知命令或非法参数数。 */
    uint32_t overflows;                   /**< 超长行或输入环满次数。 */
    uint32_t rejected;                    /**< 未就绪或忙导致的拒绝数。 */
} debug_shell_t;

/** @brief 查询统计。 */
typedef struct {
    uint32_t commands;  /**< 已执行命令数。 */
    uint32_t invalid;   /**< 非法命令数。 */
    uint32_t overflows; /**< 超长输入次数。 */
    uint32_t rejected;  /**< 调用拒绝次数。 */
} debug_shell_stats_t;

/**
 * @brief 按值保存回调表，使板级初始化退出后仍可输出命令应答。
 * @param[out] shell 待初始化对象。
 * @param[in] bindings 非空回调表，调用期间借用；回调上下文须覆盖 Shell 运行期。
 * @retval OK 已初始化。
 * @retval EINVAL 参数为空或输出回调缺失。
 * @note 不启动 UART；板级在调用前完成 USART 初始化和接收中断注册。
 */
status_t debug_shell_init(debug_shell_t *shell, const debug_shell_bindings_t *bindings);

/**
 * @brief 从 UART 中断或轮询入口送入一个字节。
 * @param[in,out] shell 对象。
 * @param[in] byte 接收字节。
 * @retval OK 已进入环形缓存。
 * @retval EBUSY 缓存已满，计溢出并丢弃新字节。
 * @retval EINVAL 对象为空。
 * @note 只写缓存，不解析命令；解析在主循环的 debug_shell_step() 完成。
 */
status_t debug_shell_rx(debug_shell_t *shell, uint8_t byte);

/**
 * @brief 按预算解析输入并执行完整命令行。
 * @param[in,out] shell 对象。
 * @param[in] now_us 当前本地时间，预留给异步命令期限。
 * @param[in] budget 本次最多消费的输入字节数。
 * @return 下一次需要调用的期限，当前版本无异步等待时返回 UINT64_MAX。
 * @note 必须由主循环调用；命令处理中的输出回调可以阻塞很短时间。
 */
uint64_t debug_shell_step(debug_shell_t *shell, uint64_t now_us, unsigned budget);

/**
 * @brief 读取统计快照。
 * @param[in] shell 对象。
 * @param[out] out 统计。
 */
void debug_shell_get_stats(const debug_shell_t *shell, debug_shell_stats_t *out);

#endif
