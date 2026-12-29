/**
 * @file test_shell.c
 * @brief F407 Debug Shell 主机测试
 * @details 用内存输出替身验证帮助、状态、未知命令、CRLF 和超长行处理。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "debug_shell.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static char s_output[2048]; /**< 测试捕获的输出缓冲。 */
static size_t s_output_length;

/**
 * @brief 追加输出并保证尾部有零结尾。
 * @param[in] ctx 未使用。
 * @param[in] data 输出字节。
 * @param[in] length 字节数。
 * @note 超出缓冲的输出被截断，测试只检查前缀内容。
 */
static void fake_write(void *ctx, const uint8_t *data, size_t length)
{
    (void)ctx;
    size_t room = sizeof(s_output) - 1U - s_output_length;

    if (length > room) {
        length = room;
    }

    memcpy(s_output + s_output_length, data, length);
    s_output_length += length;
    s_output[s_output_length] = '\0';
}

/**
 * @brief 生成固定的状态文本。
 * @param[in] ctx 未使用。
 * @param[out] out 输出缓冲。
 * @param[in] capacity 容量。
 */
static void fake_status(void *ctx, char *out, size_t capacity)
{
    (void)ctx;
    (void)snprintf(out, capacity, "status ok\r\n");
}

/**
 * @brief 喂入一段文本并推进解析器。
 * @param[in,out] shell 对象。
 * @param[in] text 输入文本。
 */
static void feed(debug_shell_t *shell, const char *text)
{
    for (size_t i = 0U; text[i] != '\0'; ++i) {
        (void)debug_shell_rx(shell, (uint8_t)text[i]);
        (void)debug_shell_step(shell, 0U, 1U);
    }
}

/**
 * @brief 模拟应用初始化结束后回调表原地址被栈帧复用，再发送完整 help 命令。
 * @note 在对象仍有效时清空原表，稳定复现旧实现对调用方地址的依赖。
 */
static void test_bindings_snapshot(void)
{
    debug_shell_t shell             = {0};
    debug_shell_bindings_t bindings = {.write = fake_write};

    assert(debug_shell_init(&shell, &bindings) == OK);
    memset(&bindings, 0, sizeof(bindings));
    s_output_length = 0U;
    s_output[0]     = '\0';
    feed(&shell, "help\r\n");

    assert(strstr(s_output, "Commands:") != NULL);
}

/** @brief 执行 Shell 主机测试。 @return 全部通过时为零。 */
int main(void)
{
    test_bindings_snapshot();
    debug_shell_t shell                   = {0};
    const debug_shell_bindings_t bindings = {
        .ctx    = NULL,
        .write  = fake_write,
        .status = fake_status};

    s_output[0]     = '\0';
    s_output_length = 0U;
    assert(debug_shell_init(&shell, &bindings) == OK);

    feed(&shell, "help\r\n");
    assert(strstr(s_output, "Commands:") != NULL);

    feed(&shell, "status\n");
    assert(strstr(s_output, "status ok") != NULL);

    feed(&shell, "bogus\n");
    assert(strstr(s_output, "unknown command") != NULL);

    feed(&shell, "h21e\n");
    assert(strstr(s_output, "H21E bench send not bound") != NULL);

    char long_line[320];

    memset(long_line, 'a', sizeof(long_line) - 2U);
    long_line[sizeof(long_line) - 2U] = '\n';
    long_line[sizeof(long_line) - 1U] = '\0';
    feed(&shell, long_line);
    assert(strstr(s_output, "line too long") != NULL);

    debug_shell_stats_t stats = {0};
    debug_shell_get_stats(&shell, &stats);
    assert(stats.commands == 3U && stats.invalid == 2U);
    return 0;
}
