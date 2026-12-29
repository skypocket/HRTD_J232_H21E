/**
 * @file status.c
 * @brief 状态码名称映射
 * @details 仅供诊断输出使用，不参与任何控制判定。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "status.h"

#include <stddef.h>

/**
 * @brief 把状态码映射为稳定的诊断名称。
 * @param[in] status 待输出的状态值；未知值不会触发数组越界。
 * @return 静态字符串，调用方不得写入或释放。
 */
const char *status_name(status_t status)
{
    static const char *const s_names[] = {
        "OK", "EAGAIN", "EBUSY", "EINVAL", "EUNSUP", "EIO", "ETIME", "EAUTH"};
    const size_t count = sizeof(s_names) / sizeof(s_names[0]);

    if ((size_t)status >= count) {
        return "EUNKNOWN";
    }

    return s_names[(size_t)status];
}
