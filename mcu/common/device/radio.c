/**
 * @file radio.c
 * @brief 无线设备注册表与操作表分派
 * @details 本文件只做参数检查和调用分派，不访问具体芯片。驱动失败时统一维护
 *          radio_dev_t.ready，使上层不会把失败初始化后的设备当作可用实例。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "radio.h"

#include <string.h>

/**
 * @brief 检查注册名在固定容量内以零结尾。
 * @param[in] name 待检查的名称。
 * @return 名称非空且长度小于 RADIO_NAME_MAX 时为 true。
 * @note 不使用 strnlen，避免目标 C 库对 POSIX 扩展的依赖。
 */
static bool valid_name(const char *name)
{
    if (name == NULL) {
        return false;
    }

    for (size_t i = 0U; i < RADIO_NAME_MAX; ++i) {
        if (name[i] == '\0') {
            return true;
        }
    }

    return false;
}

/**
 * @brief 校验设备实例、操作表和名称都在可用状态。
 * @param[in] dev 待检查设备，可为空。
 * @return 设备完整且名称长度受控时为 true。
 * @note 纯检查函数，不读写设备运行数据。
 */
static bool valid_device(const radio_dev_t *dev)
{
    return dev != NULL && dev->name != NULL && dev->api != NULL &&
           dev->api->init != NULL && dev->api->caps != NULL &&
           dev->api->configure != NULL && dev->api->profile_get != NULL &&
           dev->api->get_phy != NULL && dev->api->submit_tx != NULL &&
           dev->api->open_rx != NULL && dev->api->set_power_policy != NULL &&
           dev->api->idle_until != NULL && dev->api->get_power_stats != NULL &&
           dev->api->step != NULL && dev->api->take_event != NULL &&
           dev->api->stop != NULL &&
           valid_name(dev->name);
}

/**
 * @brief 把设备登记到板级注册表并拒绝重名。
 * @param[in,out] reg 注册表。
 * @param[in] dev 名称和操作表完整的设备。
 * @return 登记结果：空参数或重名为 EINVAL，容量不足为 EBUSY。
 * @note 注册本身不初始化硬件，驱动在后续 radio_init() 才可访问总线。
 */
status_t radio_register(radio_registry_t *reg, radio_dev_t *dev)
{
    if (reg == NULL || !valid_device(dev) || reg->count > RADIO_REGISTRY_MAX) {
        return EINVAL;
    }

    for (uint32_t i = 0U; i < reg->count; ++i) {
        if (reg->devices[i] == dev || strcmp(reg->devices[i]->name, dev->name) == 0) {
            return EINVAL;
        }
    }

    if (reg->count == RADIO_REGISTRY_MAX) {
        return EBUSY;
    }

    reg->devices[reg->count] = dev;
    ++reg->count;
    return OK;
}

/**
 * @brief 按名称查找已注册设备。
 * @param[in] reg 注册表。
 * @param[in] name 要匹配的名称。
 * @param[out] out 成功时写入设备指针。
 * @return 找到为 OK；没有同名设备为 EAGAIN；参数非法为 EINVAL。
 */
status_t radio_find(const radio_registry_t *reg, const char *name, radio_dev_t **out)
{
    if (reg == NULL || name == NULL || out == NULL || reg->count > RADIO_REGISTRY_MAX) {
        return EINVAL;
    }

    for (uint32_t i = 0U; i < reg->count; ++i) {
        if (strcmp(reg->devices[i]->name, name) == 0) {
            *out = reg->devices[i];
            return OK;
        }
    }

    return EAGAIN;
}

/**
 * @brief 调用驱动初始化并只在成功后置 ready。
 * @param[in,out] dev 待初始化设备。
 * @return 驱动结果；参数非法返回 EINVAL。失败后设备保持未就绪并拒绝后续操作。
 */
status_t radio_init(radio_dev_t *dev)
{
    if (!valid_device(dev)) {
        return EINVAL;
    }

    dev->ready      = false;
    status_t status = dev->api->init(dev);

    if (status == OK) {
        dev->ready = true;
    }

    return status;
}

/**
 * @brief 查询设备能力。
 * @param[in] dev 设备。
 * @param[out] out 能力输出。
 * @return OK 或 EINVAL；设备未就绪返回 EAGAIN。
 */
status_t radio_caps(const radio_dev_t *dev, radio_caps_t *out)
{
    if (dev == NULL || out == NULL) {
        return EINVAL;
    }

    if (!dev->ready) {
        return EAGAIN;
    }

    return dev->api->caps(dev, out);
}

/**
 * @brief 仅在已就绪设备上执行配置。
 * @param[in,out] dev 设备。
 * @param[in] phy 目标 PHY。
 * @return 驱动结果；未就绪为 EAGAIN，空参数为 EINVAL。
 */
status_t radio_configure(radio_dev_t *dev, const radio_phy_t *phy)
{
    if (!valid_device(dev) || phy == NULL) {
        return EINVAL;
    }

    if (!dev->ready) {
        return EAGAIN;
    }

    return dev->api->configure(dev, phy);
}

/**
 * @brief 查询指定档位。
 * @param[in] dev 设备。
 * @param[in] index 档位序号。
 * @param[out] out 档位输出。
 * @return 驱动结果；未就绪为 EAGAIN，空参数为 EINVAL。
 */
status_t radio_profile_get(const radio_dev_t *dev, uint16_t index, radio_profile_t *out)
{
    if (!valid_device(dev) || out == NULL) {
        return EINVAL;
    }

    if (!dev->ready) {
        return EAGAIN;
    }

    return dev->api->profile_get(dev, index, out);
}

/**
 * @brief 读取实际生效的 PHY。
 * @param[in] dev 设备。
 * @param[out] out PHY 输出。
 * @return 驱动结果；未就绪为 EAGAIN，空参数为 EINVAL。
 */
status_t radio_get_phy(const radio_dev_t *dev, radio_phy_t *out)
{
    if (!valid_device(dev) || out == NULL) {
        return EINVAL;
    }

    if (!dev->ready) {
        return EAGAIN;
    }

    return dev->api->get_phy(dev, out);
}

/**
 * @brief 转发定时发送请求，不在此处分配或复制报文。
 * @param[in,out] dev 设备。
 * @param[in] request 发送请求。
 * @return 驱动结果；未就绪为 EAGAIN，空参数为 EINVAL。
 * @note 报文所有权仍按 radio_tx_req_t 的约定由驱动借用至完成事件。
 */
status_t radio_submit_tx(radio_dev_t *dev, const radio_tx_req_t *request)
{
    if (!valid_device(dev) || request == NULL) {
        return EINVAL;
    }

    if (!dev->ready) {
        return EAGAIN;
    }

    return dev->api->submit_tx(dev, request);
}

/**
 * @brief 转发接收窗口请求。
 * @param[in,out] dev 设备。
 * @param[in] window 接收窗口。
 * @return 驱动结果；未就绪为 EAGAIN，空参数为 EINVAL。
 */
status_t radio_open_rx(radio_dev_t *dev, const radio_window_t *window)
{
    if (!valid_device(dev) || window == NULL) {
        return EINVAL;
    }

    if (!dev->ready) {
        return EAGAIN;
    }

    return dev->api->open_rx(dev, window);
}

/**
 * @brief 转发电源策略设置。
 * @param[in,out] dev 设备。
 * @param[in] policy 新策略。
 * @return 驱动结果；未就绪为 EAGAIN，空参数为 EINVAL。
 */
status_t radio_set_power_policy(radio_dev_t *dev, const radio_power_policy_t *policy)
{
    if (!valid_device(dev) || policy == NULL) {
        return EINVAL;
    }

    if (!dev->ready) {
        return EAGAIN;
    }

    return dev->api->set_power_policy(dev, policy);
}

/**
 * @brief 通知设备空闲截止，供其选择休眠或待机。
 * @param[in,out] dev 设备。
 * @param[in] now_us 当前时刻。
 * @param[in] next_window_us 下一窗口起点。
 * @return 驱动结果；未就绪为 EAGAIN。
 */
status_t radio_idle_until(radio_dev_t *dev, uint64_t now_us, uint64_t next_window_us)
{
    if (!valid_device(dev)) {
        return EINVAL;
    }

    if (!dev->ready) {
        return EAGAIN;
    }

    return dev->api->idle_until(dev, now_us, next_window_us);
}

/**
 * @brief 读取电源统计；未就绪时把已清零的统计写入输出。
 * @param[in] dev 设备。
 * @param[out] out 输出统计，可为空。
 */
void radio_get_power_stats(const radio_dev_t *dev, radio_power_stats_t *out)
{
    if (out == NULL) {
        return;
    }

    memset(out, 0, sizeof(*out));
    if (out != NULL && dev != NULL && dev->api != NULL && dev->api->get_power_stats != NULL) {
        dev->api->get_power_stats(dev, out);
    }
}

/**
 * @brief 推进设备状态机。
 * @param[in,out] dev 设备。
 * @param[in] now_us 当前时刻。
 * @param[in] budget 本次处理预算。
 * @return 下一本地期限；未就绪或参数错误时返回 UINT64_MAX。
 */
uint64_t radio_step(radio_dev_t *dev, uint64_t now_us, unsigned budget)
{
    if (!valid_device(dev) || !dev->ready || budget == 0U) {
        return UINT64_MAX;
    }

    return dev->api->step(dev, now_us, budget);
}

/**
 * @brief 领取设备事件。
 * @param[in,out] dev 设备。
 * @param[out] out 事件副本。
 * @return 驱动结果；未就绪为 EAGAIN，空参数为 EINVAL。
 */
status_t radio_take_event(radio_dev_t *dev, radio_event_t *out)
{
    if (!valid_device(dev) || out == NULL) {
        return EINVAL;
    }

    if (!dev->ready) {
        return EAGAIN;
    }

    return dev->api->take_event(dev, out);
}

/**
 * @brief 停止设备；成功后才撤销 ready 标志。
 * @param[in,out] dev 设备。
 * @param[in] deadline_us 停止期限。
 * @return 驱动结果；失败时 ready 保持原值以提示缓冲仍被借用。
 */
status_t radio_stop(radio_dev_t *dev, uint64_t deadline_us)
{
    if (!valid_device(dev)) {
        return EINVAL;
    }

    status_t status = dev->api->stop(dev, deadline_us);

    if (status == OK) {
        dev->ready = false;
    }

    return status;
}
