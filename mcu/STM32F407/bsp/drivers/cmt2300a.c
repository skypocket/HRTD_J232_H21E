/**
 * @file cmt2300a.c
 * @brief CMT2300A 射频驱动、档位装载与事件状态机
 * @details 通过注入的 cmt_bus_ops_t 访问寄存器/FIFO，不直接依赖 STM32 HAL。
 *          当前仅启用参考工程验证过的 433.92 MHz、50 kbps 寄存器表，并在装载后
 *          把固定载荷长度写成 60 字节。其它档位可被列出，但没有寄存器表前拒绝配置。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "cmt2300a.h"

#include "device/os.h"

#include <string.h>

/** @brief CMT2300A 寄存器地址。 */
enum {
    CMT_REG_PAYLOAD_HI = 0x44,
    CMT_REG_PAYLOAD_LO = 0x46,
    CMT_REG_MODE_CTL   = 0x60,
    CMT_REG_MODE_STA   = 0x61,
    CMT_REG_EN_CTL     = 0x62,
    CMT_REG_IO_SEL     = 0x65,
    CMT_REG_INT2_CTL   = 0x67,
    CMT_REG_INT_EN     = 0x68,
    CMT_REG_FIFO_CTL   = 0x69,
    CMT_REG_INT_CLR1   = 0x6A,
    CMT_REG_INT_CLR2   = 0x6B,
    CMT_REG_FIFO_CLR   = 0x6C,
    CMT_REG_INT_FLAG   = 0x6D,
    CMT_REG_FIFO_FLAG  = 0x6E,
    CMT_REG_RESET      = 0x7F
};

/** @brief 芯片模式命令与状态值。 */
enum {
    CMT_CMD_STBY    = 0x02,
    CMT_CMD_RX      = 0x08,
    CMT_CMD_SLEEP   = 0x10,
    CMT_CMD_TX      = 0x40,
    CMT_STATE_MASK  = 0x0F,
    CMT_STATE_SLEEP = 0x01,
    CMT_STATE_STBY  = 0x02,
    CMT_STATE_TX    = 0x03,
    CMT_STATE_RX    = 0x05
};

/** @brief 中断和 FIFO 位。 */
enum {
    CMT_INT_TX_DONE        = 0x08,
    CMT_INT_CLR_TX         = 0x04,
    CMT_INT_CLEAR_RX_MASK  = 0x3F,
    CMT_INT_PKT_OK         = 0x01,
    CMT_FIFO_TX_WRITE      = 0x05,
    CMT_FIFO_RX_READ       = 0x00,
    CMT_FIFO_CLEAR_TX      = 0x01,
    CMT_FIFO_CLEAR_RX      = 0x02,
    CMT_FIFO_RX_NOT_EMPTY  = 0x20,
    CMT_FIFO_RX_OVERRUN    = 0x08,
    CMT_ENABLE_LOCK        = 0x20,
    CMT_IO_GPIO3_INT2      = 0x20,
    CMT_INT2_SYNC_OK       = 0x04,
    CMT_INT_EN_VALUE       = 0x08 | 0x20 | 0x01,
    CMT_MODE_TIMEOUT_STEPS = 200U,
    CMT_MODE_STEP_US       = 100U,
    CMT_POLL_US            = 500U,
    CMT_RESET_DELAY_US     = 20000U,
    CMT_STANDBY_DELAY_US   = 1000U,
    CMT_TX_ERROR_DELAY_US  = 5000U
};

/** @brief 433.92 MHz、50 kbps、固定载荷的候选寄存器表，来自参考工程 RFPDK 导出。 */
static const uint8_t s_profile_433_50k[] = {
    0x00U, 0x66U, 0xECU, 0x1CU, 0x70U, 0x80U, 0x14U, 0x08U, 0x91U, 0x02U, 0x02U, 0xD0U,
    0xAEU, 0xE0U, 0x30U, 0x00U, 0x00U, 0xF4U, 0x10U, 0xE2U, 0x42U, 0x20U, 0x00U, 0x81U,
    0x42U, 0x71U, 0xCEU, 0x1CU, 0x42U, 0x5BU, 0x1CU, 0x1CU, 0x1FU, 0xF8U, 0x21U, 0x10U,
    0x62U, 0x12U, 0x0FU, 0x0AU, 0x9FU, 0x6CU, 0x29U, 0x29U, 0xC0U, 0x08U, 0x02U, 0x53U,
    0x18U, 0x00U, 0xB4U, 0x00U, 0x00U, 0x01U, 0x00U, 0x00U, 0x12U, 0x08U, 0x00U, 0xAAU,
    0x04U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0xD4U, 0x2DU, 0xAAU, 0x00U, 0x0EU, 0x00U,
    0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x60U, 0xFFU, 0x00U, 0x00U, 0x1FU, 0x10U, 0x50U,
    0xC0U, 0x0FU, 0x00U, 0x01U, 0x00U, 0x00U, 0x32U, 0x05U, 0x3FU, 0x7FU};

/** @brief 内置档位表。仅 433 MHz 50 kbps 有寄存器表，其余档位待 RFPDK 生成。 */
static const cmt_profile_t s_profiles[] = {
    {{0x0001U, "FSK_433_50K", 433920000U, 50000U, 25000U, 100000U, 60U, 10, 10, 1U},
     s_profile_433_50k,
     (uint16_t)sizeof(s_profile_433_50k)},
    {{0x0002U, "FSK_433_100K", 433920000U, 100000U, 50000U, 200000U, 60U, 10, 10, 1U}, NULL, 0U},
    {{0x0003U, "FSK_433_200K", 433920000U, 200000U, 100000U, 300000U, 60U, 10, 10, 1U}, NULL, 0U},
    {{0x0004U, "FSK_433_300K", 433920000U, 300000U, 100000U, 400000U, 60U, 10, 10, 1U}, NULL, 0U},
    {{0x0101U, "FSK_915_50K", 915000000U, 50000U, 25000U, 100000U, 60U, 10, 10, 2U}, NULL, 0U},
    {{0x0102U, "FSK_915_100K", 915000000U, 100000U, 50000U, 200000U, 60U, 10, 10, 2U}, NULL, 0U},
    {{0x0103U, "FSK_915_200K", 915000000U, 200000U, 100000U, 300000U, 60U, 10, 10, 2U}, NULL, 0U},
    {{0x0104U, "FSK_915_300K", 915000000U, 300000U, 100000U, 400000U, 60U, 10, 10, 2U}, NULL, 0U}};

/**
 * @brief 读取实例配置和运行数据。
 * @param[in] dev 公开设备。
 * @return dev->data 转换后的运行数据，指针无效时为空。
 */
static cmt2300a_data_t *cmt_data(radio_dev_t *dev)
{
    return dev == NULL ? NULL : (cmt2300a_data_t *)dev->data;
}

/**
 * @brief 读取只读实例配置。
 * @param[in] dev 公开设备。
 * @return 配置指针；未绑定时为空。
 */
static const cmt2300a_config_t *cmt_config(const radio_dev_t *dev)
{
    return dev == NULL ? NULL : (const cmt2300a_config_t *)dev->config;
}

/**
 * @brief 写一个寄存器并保留上层统一返回语义。
 * @param[in] data 驱动数据。
 * @param[in] cfg 驱动配置。
 * @param[in] address 寄存器地址。
 * @param[in] value 写入值。
 */
static void reg_write(const cmt2300a_data_t *data, const cmt2300a_config_t *cfg,
                      uint8_t address, uint8_t value)
{
    (void)data;
    cfg->bus->write_reg(cfg->bus->ctx, address, value);
}

/**
 * @brief 读一个寄存器。
 * @param[in] cfg 驱动配置。
 * @param[in] address 寄存器地址。
 * @return 芯片返回值。
 */
static uint8_t reg_read(const cmt2300a_config_t *cfg, uint8_t address)
{
    return cfg->bus->read_reg(cfg->bus->ctx, address);
}

/**
 * @brief 延时，供复位、模式切换和总线建立时间使用。
 * @param[in] cfg 驱动配置。
 * @param[in] us 延时微秒数。
 * @note 在任务上下文调用，不在 ISR 内使用。
 */
static void bus_delay(const cmt2300a_config_t *cfg, uint32_t us)
{
    cfg->bus->delay_us(cfg->bus->ctx, us);
}

/**
 * @brief 在当前阶段把已用时间计入对应模式。
 * @param[in,out] data 驱动数据。
 * @param[in] now_us 当前本地时间。
 * @note 只按模式统计驻留时间；模式切换前必须先调用，避免把切换延迟算到新模式。
 */
static void account_state(cmt2300a_data_t *data, uint64_t now_us)
{
    static const uint8_t map[] = {0U, 1U, 2U, 3U, 4U, 1U};

    if (data->last_account_us != 0U && now_us > data->last_account_us) {
        size_t index = (size_t)data->mode < sizeof(map) ? map[data->mode] : 1U;

        data->state_time_us[index] += now_us - data->last_account_us;
    }

    data->last_account_us = now_us;
}

/**
 * @brief 写入目标模式并轮询模式状态，直到观察到期望值或超时。
 * @param[in,out] data 驱动数据。
 * @param[in] cfg 驱动配置。
 * @param[in] command 模式控制命令。
 * @param[in] expected 模式状态低四位期望值。
 * @retval OK 已在超时前观察到目标状态。
 * @retval ETIME 模式状态未在预算内变化。
 * @note 等待期间只轮询模式状态；调用者需保证不在 ISR 和临界区内调用。
 */
static status_t set_mode(cmt2300a_data_t *data, const cmt2300a_config_t *cfg,
                         uint8_t command, uint8_t expected)
{
    reg_write(data, cfg, CMT_REG_MODE_CTL, command);
    bus_delay(cfg, CMT_MODE_STEP_US);

    for (unsigned int i = 0U; i < CMT_MODE_TIMEOUT_STEPS; ++i) {
        if ((reg_read(cfg, CMT_REG_MODE_STA) & CMT_STATE_MASK) == expected) {
            switch (expected) {
                case CMT_STATE_SLEEP:
                    data->mode = CMT_MODE_SLEEP;
                    break;
                case CMT_STATE_STBY:
                    data->mode = CMT_MODE_STANDBY;
                    break;
                case CMT_STATE_TX:
                    data->mode = CMT_MODE_TX;
                    break;
                case CMT_STATE_RX:
                    data->mode = CMT_MODE_RX;
                    break;
                default:
                    break;
            }
            return OK;
        }

        bus_delay(cfg, CMT_MODE_STEP_US);
    }

    return ETIME;
}

/**
 * @brief 向事件队列压入一条事件，队列满时保留已有事件。
 * @param[in,out] data 驱动数据。
 * @param[in] event 待复制事件。
 * @note 事件队列满时丢弃新事件，不覆盖尚未被工作单元领取的旧事件。
 */
static void push_event(cmt2300a_data_t *data, const radio_event_t *event)
{
    if (data->event_count == RADIO_EVENT_DEPTH) {
        return;
    }

    data->events[data->event_tail] = *event;
    data->event_tail               = (uint8_t)((data->event_tail + 1U) % RADIO_EVENT_DEPTH);
    ++data->event_count;
}

/**
 * @brief 生成设备错误事件。
 * @param[in,out] data 驱动数据。
 * @param[in] status 错误原因。
 * @param[in] now_us 发生时间。
 */
static void push_error(cmt2300a_data_t *data, status_t status, uint64_t now_us)
{
    radio_event_t event = {
        .kind          = RADIO_EVENT_ERROR,
        .status        = status,
        .ticks         = now_us,
        .stamp_quality = RADIO_STAMP_ESTIMATED};

    push_event(data, &event);
}

/**
 * @brief 从表内查找匹配请求 PHY 的档位。
 * @param[in] profiles 档位表。
 * @param[in] count 表项数。
 * @param[in] phy 目标参数。
 * @return 匹配的表内下标，未找到返回 count。
 * @note profile_id 非零时按编号匹配，否则按频率和速率匹配。
 */
static uint16_t find_profile(const cmt_profile_t *profiles, uint16_t count,
                             const radio_phy_t *phy)
{
    for (uint16_t i = 0U; i < count; ++i) {
        const radio_profile_t *info = &profiles[i].info;

        if (info->id == phy->profile_id && phy->profile_id != 0U) {
            return i;
        }

        if (phy->profile_id == 0U && info->frequency_hz == phy->frequency_hz &&
            info->bitrate_bps == phy->bitrate_bps) {
            return i;
        }
    }

    return count;
}

/**
 * @brief 把固定载荷长度写入芯片并按位读回核对。
 * @param[in] cfg 驱动配置。
 * @param[in] length 载荷字节数。
 * @retval OK 高位和低位读回均一致。
 * @retval EIO 任一寄存器读回不符。
 * @note CMT2300A 的 12 位载荷长度高 3 位在 0x44 的 bit6:4，低 8 位在 0x46。
 */
static status_t write_payload_length(const cmt2300a_config_t *cfg, uint16_t length)
{
    uint8_t high = reg_read(cfg, CMT_REG_PAYLOAD_HI);

    high = (uint8_t)((high & 0x8FU) | (uint8_t)(((length >> 8U) & 0x07U) << 4U));
    reg_write(NULL, cfg, CMT_REG_PAYLOAD_HI, high);
    reg_write(NULL, cfg, CMT_REG_PAYLOAD_LO, (uint8_t)length);

    uint8_t read_high = reg_read(cfg, CMT_REG_PAYLOAD_HI);
    uint8_t read_low  = reg_read(cfg, CMT_REG_PAYLOAD_LO);

    if (((read_high >> 4U) & 0x07U) != ((length >> 8U) & 0x07U) || read_low != (uint8_t)length) {
        return EIO;
    }

    return OK;
}

/**
 * @brief 复位芯片、装载档位寄存器并设置中断/FIFO 路由。
 * @param[in,out] data 驱动数据。
 * @param[in] cfg 驱动配置。
 * @param[in] profile 已选中的档位。
 * @retval OK 寄存器已写入并读回关键项。
 * @retval EUNSUP 该档位没有已验证寄存器表。
 * @retval EIO 载荷长度或模式状态读回失败。
 * @note 装载后进入待机，不自动打开 RX 窗口。
 */
static status_t apply_profile(cmt2300a_data_t *data, const cmt2300a_config_t *cfg,
                              const cmt_profile_t *profile)
{
    if (profile->registers == NULL || profile->register_count == 0U) {
        return EUNSUP;
    }

    reg_write(data, cfg, CMT_REG_RESET, 0xFFU);
    bus_delay(cfg, CMT_RESET_DELAY_US);
    if (set_mode(data, cfg, CMT_CMD_STBY, CMT_STATE_STBY) != OK) {
        data->mode = CMT_MODE_ERROR;
        return EIO;
    }
    bus_delay(cfg, CMT_STANDBY_DELAY_US);

    for (uint16_t address = 0U; address < profile->register_count; ++address) {
        reg_write(data, cfg, (uint8_t)address, profile->registers[address]);
    }

    if (write_payload_length(cfg, cfg->fixed_payload) != OK) {
        data->mode = CMT_MODE_ERROR;
        return EIO;
    }

    reg_write(data, cfg, CMT_REG_EN_CTL, CMT_ENABLE_LOCK);
    reg_write(data, cfg, CMT_REG_IO_SEL, CMT_IO_GPIO3_INT2);
    reg_write(data, cfg, CMT_REG_INT2_CTL, CMT_INT2_SYNC_OK);
    reg_write(data, cfg, CMT_REG_INT_EN, CMT_INT_EN_VALUE);
    reg_write(data, cfg, CMT_REG_INT_CLR2, CMT_INT_CLEAR_RX_MASK);
    reg_write(data, cfg, CMT_REG_FIFO_CLR, CMT_FIFO_CLEAR_TX | CMT_FIFO_CLEAR_RX);
    reg_write(data, cfg, CMT_REG_FIFO_CTL, CMT_FIFO_RX_READ);

    data->mode = CMT_MODE_STANDBY;
    return OK;
}

/**
 * @brief 选择内置或板级外部档位表。
 * @param[in] dev 公开设备。
 * @param[in] cfg 驱动配置。
 * @param[out] count 表项数。
 * @return 档位表首地址。
 */
static const cmt_profile_t *profile_table(const radio_dev_t *dev, const cmt2300a_config_t *cfg,
                                          uint16_t *count)
{
    (void)dev;
    if (cfg->profiles != NULL && cfg->profile_count != 0U) {
        *count = cfg->profile_count;
        return cfg->profiles;
    }

    *count = (uint16_t)(sizeof(s_profiles) / sizeof(s_profiles[0]));
    return s_profiles;
}

/**
 * @brief 停止收发并撤销窗口，但保留设备完成状态。
 * @param[in,out] data 驱动数据。
 * @param[in] cfg 驱动配置。
 * @param[in] now_us 停止时刻。
 * @note 在途发送产生 ETIME 完成事件；接收窗口产生 RX_END 事件。
 */
static void cancel_activity(cmt2300a_data_t *data, const cmt2300a_config_t *cfg, uint64_t now_us)
{
    if (data->tx_pending || data->tx_active) {
        radio_event_t event = {
            .kind          = RADIO_EVENT_TX_DONE,
            .token         = data->tx_token,
            .generation    = data->tx_generation,
            .status        = ETIME,
            .ticks         = now_us,
            .stamp_quality = RADIO_STAMP_ESTIMATED};

        data->tx_pending = false;
        data->tx_active  = false;
        ++data->tx_errors;
        push_event(data, &event);
    }

    if (data->rx_window_valid || data->rx_active) {
        radio_event_t event = {
            .kind          = RADIO_EVENT_RX_END,
            .token         = data->rx_token,
            .generation    = data->rx_generation,
            .status        = OK,
            .ticks         = now_us,
            .stamp_quality = RADIO_STAMP_ESTIMATED};

        data->rx_window_valid = false;
        data->rx_active       = false;
        push_event(data, &event);
    }

    (void)set_mode(data, cfg, CMT_CMD_STBY, CMT_STATE_STBY);
}

/**
 * @brief 读取芯片模式并转换为驱动模式。
 * @param[in] cfg 驱动配置。
 * @param[out] mode 当前模式。
 * @return 读取成功返回 OK。
 */
static status_t read_mode(const cmt2300a_config_t *cfg, cmt_mode_t *mode)
{
    uint8_t state = reg_read(cfg, CMT_REG_MODE_STA) & CMT_STATE_MASK;

    switch (state) {
        case CMT_STATE_SLEEP:
            *mode = CMT_MODE_SLEEP;
            return OK;
        case CMT_STATE_STBY:
            *mode = CMT_MODE_STANDBY;
            return OK;
        case CMT_STATE_TX:
            *mode = CMT_MODE_TX;
            return OK;
        case CMT_STATE_RX:
            *mode = CMT_MODE_RX;
            return OK;
        default:
            return EIO;
    }
}

/**
 * @brief 处理一次 RX 窗口内的完整包。
 * @param[in,out] data 驱动数据。
 * @param[in] cfg 驱动配置。
 * @param[in] now_us 当前时间。
 * @note 从 FIFO 读取固定 60 字节；如果硬件捕获未到达则用本地时间换算估计值。
 */
static void receive_packet(cmt2300a_data_t *data, const cmt2300a_config_t *cfg, uint64_t now_us)
{
    if ((reg_read(cfg, CMT_REG_FIFO_FLAG) & CMT_FIFO_RX_OVERRUN) != 0U) {
        ++data->rx_overruns;
    }

    radio_event_t event = {
        .kind          = RADIO_EVENT_RX,
        .token         = data->rx_token,
        .generation    = data->rx_generation,
        .status        = OK,
        .data_len      = (uint16_t)CMT2300A_PAYLOAD_BYTES,
        .stamp_quality = RADIO_STAMP_ESTIMATED};

    uint32_t key   = os_lock();
    bool have_irq  = data->irq_count != data->consumed_irq;
    uint64_t ticks = data->irq_ticks;

    if (have_irq) {
        data->consumed_irq = data->irq_count;
    }
    os_unlock(key);

    cfg->bus->read_fifo(cfg->bus->ctx, event.data, CMT2300A_PAYLOAD_BYTES);
    if (have_irq) {
        event.ticks         = ticks;
        event.stamp_quality = RADIO_STAMP_HARDWARE;
    } else if (cfg->stamp_hz != 0U) {
        event.ticks         = now_us * (uint64_t)cfg->stamp_hz / 1000000U;
        event.stamp_quality = RADIO_STAMP_ESTIMATED;
    } else {
        event.ticks         = now_us;
        event.stamp_quality = RADIO_STAMP_INVALID;
    }

    push_event(data, &event);

    reg_write(data, cfg, CMT_REG_INT_CLR2, CMT_INT_CLEAR_RX_MASK);
    reg_write(data, cfg, CMT_REG_FIFO_CLR, CMT_FIFO_CLEAR_RX);
    reg_write(data, cfg, CMT_REG_FIFO_CTL, CMT_FIFO_RX_READ);
}

/**
 * @brief 初始化芯片并装载默认业务档位。
 * @param[in,out] dev 设备。
 * @return OK 或 EIO/EUNSUP；失败时保持未就绪并记录错误模式。
 * @note 默认档位为 FSK_433_50K；后续 configure 可切换到其它已验证档位。
 */
static status_t cmt_init(radio_dev_t *dev)
{
    cmt2300a_data_t *data        = cmt_data(dev);
    const cmt2300a_config_t *cfg = cmt_config(dev);

    if (data == NULL || cfg == NULL || cfg->bus == NULL ||
        cfg->fixed_payload != CMT2300A_PAYLOAD_BYTES) {
        return EINVAL;
    }

    memset(data, 0, sizeof(*data));
    data->last_account_us      = 0U;
    data->policy.mode          = RADIO_POWER_AUTO_SLEEP;
    data->policy.wake_guard_us = cfg->wake_guard_us;
    data->policy.min_sleep_us  = cfg->min_sleep_us;
    data->mode                 = CMT_MODE_STOPPED;

    uint16_t count             = 0U;
    const cmt_profile_t *table = profile_table(dev, cfg, &count);
    uint16_t index             = find_profile(table, count,
                                              &(radio_phy_t){.frequency_hz = 433920000U,
                                                             .bitrate_bps  = 50000U});

    if (index >= count) {
        return EINVAL;
    }

    status_t status = apply_profile(data, cfg, &table[index]);

    if (status != OK) {
        data->mode = CMT_MODE_ERROR;
        return EIO;
    }

    data->active_profile = index;
    data->phy            = (radio_phy_t){
        .frequency_hz  = table[index].info.frequency_hz,
        .bitrate_bps   = table[index].info.bitrate_bps,
        .payload_bytes = table[index].info.packet_bytes,
        .profile_id    = table[index].info.id,
        .tx_power_dbm  = table[index].info.power_min_dbm};
    data->phy_valid = true;
    return OK;
}

/**
 * @brief 查询设备能力。
 * @param[in] dev 设备。
 * @param[out] out 能力。
 * @return OK 或 EINVAL。
 */
static status_t cmt_caps(const radio_dev_t *dev, radio_caps_t *out)
{
    const cmt2300a_config_t *cfg = cmt_config(dev);

    if (cfg == NULL || out == NULL) {
        return EINVAL;
    }

    *out = (radio_caps_t){
        .max_payload   = CMT2300A_PAYLOAD_BYTES,
        .fixed_payload = CMT2300A_PAYLOAD_BYTES,
        .features      = RADIO_FEATURE_HALF_DUPLEX | RADIO_FEATURE_BROADCAST |
                         RADIO_FEATURE_TIMED_TX | RADIO_FEATURE_TIMED_RX |
                         (cfg->stamp_hz != 0U ? RADIO_FEATURE_STAMP : 0U),
        .turnaround_us = cfg->turnaround_us,
        .stamp_hz      = cfg->stamp_hz};
    return OK;
}

/**
 * @brief 按 PHY 选择已验证档位并装载。
 * @param[in,out] dev 设备。
 * @param[in] phy 目标参数。
 * @return 档位匹配、寄存器表可用且装载成功为 OK；否则 EUNSUP/EINVAL/EIO。
 */
static status_t cmt_configure(radio_dev_t *dev, const radio_phy_t *phy)
{
    cmt2300a_data_t *data        = cmt_data(dev);
    const cmt2300a_config_t *cfg = cmt_config(dev);

    if (data == NULL || cfg == NULL || phy == NULL) {
        return EINVAL;
    }

    if (phy->payload_bytes != cfg->fixed_payload) {
        return EUNSUP;
    }

    uint16_t count             = 0U;
    const cmt_profile_t *table = profile_table(dev, cfg, &count);
    uint16_t index             = find_profile(table, count, phy);

    if (index >= count) {
        return EUNSUP;
    }

    const radio_profile_t *info = &table[index].info;

    if (phy->tx_power_dbm < info->power_min_dbm || phy->tx_power_dbm > info->power_max_dbm) {
        return EUNSUP;
    }

    status_t status = apply_profile(data, cfg, &table[index]);

    if (status != OK) {
        data->mode = CMT_MODE_ERROR;
        return status;
    }

    data->active_profile = index;
    data->phy            = *phy;
    data->phy            = (radio_phy_t){
        .frequency_hz  = info->frequency_hz,
        .bitrate_bps   = info->bitrate_bps,
        .payload_bytes = info->packet_bytes,
        .profile_id    = info->id,
        .tx_power_dbm  = info->power_min_dbm};
    data->phy_valid = true;
    return OK;
}

/**
 * @brief 读取指定档位描述。
 * @param[in] dev 设备。
 * @param[in] index 档位序号。
 * @param[out] out 描述。
 * @return 找到为 OK；越界为 EAGAIN。
 */
static status_t cmt_profile_get(const radio_dev_t *dev, uint16_t index, radio_profile_t *out)
{
    const cmt2300a_config_t *cfg = cmt_config(dev);

    if (cfg == NULL || out == NULL) {
        return EINVAL;
    }

    uint16_t count             = 0U;
    const cmt_profile_t *table = profile_table(dev, cfg, &count);

    if (index >= count) {
        return EAGAIN;
    }

    *out = table[index].info;
    return OK;
}

/**
 * @brief 返回当前已生效的 PHY。
 * @param[in] dev 设备。
 * @param[out] out 输出。
 * @return 配置过时为 OK，否则 EAGAIN。
 */
static status_t cmt_get_phy(const radio_dev_t *dev, radio_phy_t *out)
{
    const cmt2300a_data_t *data = dev == NULL ? NULL : (const cmt2300a_data_t *)dev->data;

    if (data == NULL || out == NULL) {
        return EINVAL;
    }

    if (!data->phy_valid) {
        return EAGAIN;
    }

    *out = data->phy;
    return OK;
}

/**
 * @brief 受理一笔发送，复制 60 字节载荷并记录期限。
 * @param[in,out] dev 设备。
 * @param[in] request 发送请求。
 * @return OK 或 EBUSY/ETIME/EINVAL。
 * @note 同一时间只保存一笔发送；报文在提交时复制，不借用调用方缓冲。
 */
static status_t cmt_submit_tx(radio_dev_t *dev, const radio_tx_req_t *request)
{
    cmt2300a_data_t *data = cmt_data(dev);

    if (data == NULL || request == NULL || request->data == NULL) {
        return EINVAL;
    }

    if (request->len != CMT2300A_PAYLOAD_BYTES ||
        request->due.finish_by_us < request->due.not_before_us) {
        return EINVAL;
    }

    if (data->tx_pending || data->tx_active) {
        return EBUSY;
    }

    if (data->last_account_us != 0U && request->due.finish_by_us < data->last_account_us) {
        return ETIME;
    }

    memcpy(data->tx_frame, request->data, request->len);
    data->tx_len        = request->len;
    data->tx_token      = request->token;
    data->tx_generation = request->generation;
    data->tx_due        = request->due;
    data->tx_pending    = true;
    return OK;
}

/**
 * @brief 记录接收窗口，实际开启在 step 中按时间执行。
 * @param[in,out] dev 设备。
 * @param[in] window 接收窗口。
 * @return OK 或 EINVAL。
 * @note 新窗口替换旧窗口，旧窗口在 step 中产生 RX_END 事件。
 */
static status_t cmt_open_rx(radio_dev_t *dev, const radio_window_t *window)
{
    cmt2300a_data_t *data = cmt_data(dev);

    if (data == NULL || window == NULL || window->end_us <= window->start_us) {
        return EINVAL;
    }

    if (data->last_account_us != 0U && window->end_us <= data->last_account_us) {
        return ETIME;
    }

    data->rx_start_us     = window->start_us;
    data->rx_end_us       = window->end_us;
    data->rx_token        = window->token;
    data->rx_generation   = window->generation;
    data->rx_mask         = window->mask;
    data->rx_window_valid = true;
    return OK;
}

/**
 * @brief 保存电源策略。
 * @param[in,out] dev 设备。
 * @param[in] policy 新策略。
 * @return OK 或 EINVAL。
 */
static status_t cmt_set_power_policy(radio_dev_t *dev, const radio_power_policy_t *policy)
{
    cmt2300a_data_t *data = cmt_data(dev);

    if (data == NULL || policy == NULL ||
        (policy->mode != RADIO_POWER_KEEP_STANDBY && policy->mode != RADIO_POWER_AUTO_SLEEP)) {
        return EINVAL;
    }

    data->policy = *policy;
    return OK;
}

/**
 * @brief 记录下一业务窗口，休眠决策推迟到 step 以避免在总线调用外修改模式。
 * @param[in,out] dev 设备。
 * @param[in] now_us 当前时间。
 * @param[in] next_window_us 下一窗口。
 * @return OK 或 EINVAL。
 */
static status_t cmt_idle_until(radio_dev_t *dev, uint64_t now_us, uint64_t next_window_us)
{
    cmt2300a_data_t *data = cmt_data(dev);

    if (data == NULL) {
        return EINVAL;
    }

    data->next_window_us = next_window_us < now_us ? now_us : next_window_us;
    return OK;
}

/**
 * @brief 输出电源驻留和错误统计。
 * @param[in] dev 设备。
 * @param[out] out 统计。
 */
static void cmt_get_power_stats(const radio_dev_t *dev, radio_power_stats_t *out)
{
    const cmt2300a_data_t *data = dev == NULL ? NULL : (const cmt2300a_data_t *)dev->data;

    if (data == NULL || out == NULL) {
        return;
    }

    out->mode = data->policy.mode;
    memcpy(out->state_time_us, data->state_time_us, sizeof(out->state_time_us));
    out->wake_count  = data->wake_count;
    out->wake_errors = data->wake_errors;
    out->sleep_count = data->sleep_count;
    out->tx_errors   = data->tx_errors;
}

/**
 * @brief 推进发送、接收、休眠和故障恢复。
 * @param[in,out] dev 设备。
 * @param[in] now_us 当前时间。
 * @param[in] budget 本次预算，必须大于零。
 * @return 下一次需要调用的期限。
 */
static uint64_t cmt_step(radio_dev_t *dev, uint64_t now_us, unsigned budget)
{
    cmt2300a_data_t *data        = cmt_data(dev);
    const cmt2300a_config_t *cfg = cmt_config(dev);

    if (data == NULL || cfg == NULL || budget == 0U) {
        return UINT64_MAX;
    }

    account_state(data, now_us);
    uint64_t deadline = UINT64_MAX;

    if (data->mode == CMT_MODE_ERROR) {
        uint16_t count             = 0U;
        const cmt_profile_t *table = profile_table(dev, cfg, &count);

        if (data->active_profile < count &&
            apply_profile(data, cfg, &table[data->active_profile]) == OK) {
            return now_us + CMT_POLL_US;
        }

        push_error(data, EIO, now_us);
        return now_us + CMT_TX_ERROR_DELAY_US;
    }

    if (data->tx_active) {
        if ((reg_read(cfg, CMT_REG_INT_CLR1) & CMT_INT_TX_DONE) != 0U) {
            radio_event_t event = {
                .kind          = RADIO_EVENT_TX_DONE,
                .token         = data->tx_token,
                .generation    = data->tx_generation,
                .status        = OK,
                .ticks         = now_us,
                .stamp_quality = RADIO_STAMP_ESTIMATED};

            reg_write(data, cfg, CMT_REG_INT_CLR1, CMT_INT_CLR_TX);
            (void)set_mode(data, cfg, CMT_CMD_STBY, CMT_STATE_STBY);
            data->tx_active  = false;
            data->tx_pending = false;
            push_event(data, &event);
        } else if (now_us > data->tx_due.finish_by_us) {
            cancel_activity(data, cfg, now_us);
        } else {
            deadline = data->tx_due.finish_by_us;
        }
    }

    if (!data->tx_active && data->tx_pending) {
        if (now_us > data->tx_due.finish_by_us) {
            cancel_activity(data, cfg, now_us);
        } else if (now_us >= data->tx_due.not_before_us &&
                   !(data->rx_window_valid && now_us >= data->rx_start_us &&
                     now_us < data->rx_end_us) &&
                   !data->rx_active) {
            (void)set_mode(data, cfg, CMT_CMD_STBY, CMT_STATE_STBY);
            reg_write(data, cfg, CMT_REG_INT_CLR1, CMT_INT_CLR_TX);
            reg_write(data, cfg, CMT_REG_FIFO_CTL, CMT_FIFO_TX_WRITE);
            reg_write(data, cfg, CMT_REG_FIFO_CLR, CMT_FIFO_CLEAR_TX);
            cfg->bus->write_fifo(cfg->bus->ctx, data->tx_frame, CMT2300A_PAYLOAD_BYTES);
            if (set_mode(data, cfg, CMT_CMD_TX, CMT_STATE_TX) == OK) {
                data->tx_active = true;
                deadline        = data->tx_due.finish_by_us;
            } else {
                ++data->tx_errors;
                data->tx_pending    = false;
                data->mode          = CMT_MODE_ERROR;
                radio_event_t event = {
                    .kind          = RADIO_EVENT_TX_DONE,
                    .token         = data->tx_token,
                    .generation    = data->tx_generation,
                    .status        = EIO,
                    .ticks         = now_us,
                    .stamp_quality = RADIO_STAMP_ESTIMATED};

                push_event(data, &event);
            }
        } else if (data->tx_due.not_before_us > now_us) {
            deadline = data->tx_due.not_before_us;
        } else {
            /* 正在为接收窗口让出半双工，等待窗口结束。 */
        }
    }

    if (data->rx_active) {
        if (now_us >= data->rx_end_us) {
            radio_event_t event = {
                .kind          = RADIO_EVENT_RX_END,
                .token         = data->rx_token,
                .generation    = data->rx_generation,
                .status        = OK,
                .ticks         = now_us,
                .stamp_quality = RADIO_STAMP_ESTIMATED};

            (void)set_mode(data, cfg, CMT_CMD_STBY, CMT_STATE_STBY);
            data->rx_active       = false;
            data->rx_window_valid = false;
            push_event(data, &event);
        } else if ((reg_read(cfg, CMT_REG_INT_FLAG) & CMT_INT_PKT_OK) != 0U) {
            receive_packet(data, cfg, now_us);
            deadline = now_us + CMT_POLL_US;
        } else {
            cmt_mode_t current = CMT_MODE_ERROR;

            if (read_mode(cfg, &current) != OK || current != CMT_MODE_RX) {
                ++data->rx_overruns;
                if (set_mode(data, cfg, CMT_CMD_RX, CMT_STATE_RX) != OK) {
                    data->mode = CMT_MODE_ERROR;
                }
            }
            deadline = now_us + CMT_POLL_US;
        }
    } else if (data->rx_window_valid) {
        if (now_us >= data->rx_end_us) {
            radio_event_t event = {
                .kind          = RADIO_EVENT_RX_END,
                .token         = data->rx_token,
                .generation    = data->rx_generation,
                .status        = ETIME,
                .ticks         = now_us,
                .stamp_quality = RADIO_STAMP_ESTIMATED};

            data->rx_window_valid = false;
            push_event(data, &event);
        } else if (now_us >= data->rx_start_us && !data->tx_active && !data->tx_pending) {
            (void)set_mode(data, cfg, CMT_CMD_STBY, CMT_STATE_STBY);
            reg_write(data, cfg, CMT_REG_INT_CLR2, CMT_INT_CLEAR_RX_MASK);
            reg_write(data, cfg, CMT_REG_FIFO_CTL, CMT_FIFO_RX_READ);
            reg_write(data, cfg, CMT_REG_FIFO_CLR, CMT_FIFO_CLEAR_RX);
            if (set_mode(data, cfg, CMT_CMD_RX, CMT_STATE_RX) == OK) {
                data->rx_active = true;
                deadline        = data->rx_end_us < now_us + CMT_POLL_US ? data->rx_end_us : now_us + CMT_POLL_US;
            } else {
                data->mode = CMT_MODE_ERROR;
            }
        } else if (now_us < data->rx_start_us) {
            deadline = data->rx_start_us;
        } else {
            /* TX 正在占用半双工，窗口开始后由 TX 完成路径重新判断。 */
        }
    }

    if (!data->tx_active && !data->tx_pending && !data->rx_active && !data->rx_window_valid) {
        if (data->policy.mode == RADIO_POWER_AUTO_SLEEP && data->next_window_us > now_us) {
            uint64_t wake_at = data->next_window_us > cfg->wake_guard_us ? data->next_window_us - cfg->wake_guard_us : now_us;

            if (data->mode == CMT_MODE_SLEEP) {
                if (now_us >= wake_at) {
                    if (set_mode(data, cfg, CMT_CMD_STBY, CMT_STATE_STBY) == OK) {
                        ++data->wake_count;
                    } else {
                        ++data->wake_errors;
                        data->mode = CMT_MODE_ERROR;
                    }
                } else {
                    deadline = wake_at < deadline ? wake_at : deadline;
                }
            } else if (data->mode == CMT_MODE_STANDBY && data->next_window_us - now_us >=
                                                             (uint64_t)cfg->min_sleep_us + cfg->wake_guard_us) {
                if (set_mode(data, cfg, CMT_CMD_SLEEP, CMT_STATE_SLEEP) == OK) {
                    ++data->sleep_count;
                    deadline = wake_at < deadline ? wake_at : deadline;
                }
            } else {
                deadline = wake_at < deadline ? wake_at : deadline;
            }
        } else if (data->mode == CMT_MODE_SLEEP) {
            if (set_mode(data, cfg, CMT_CMD_STBY, CMT_STATE_STBY) == OK) {
                ++data->wake_count;
            } else {
                ++data->wake_errors;
                data->mode = CMT_MODE_ERROR;
            }
        }
    }

    return deadline == UINT64_MAX ? now_us + CMT_POLL_US : deadline;
}

/**
 * @brief 领取驱动事件。
 * @param[in,out] dev 设备。
 * @param[out] out 事件副本。
 * @return OK 或 EAGAIN/EINVAL。
 */
static status_t cmt_take_event(radio_dev_t *dev, radio_event_t *out)
{
    cmt2300a_data_t *data = cmt_data(dev);

    if (data == NULL || out == NULL) {
        return EINVAL;
    }

    if (data->event_count == 0U) {
        return EAGAIN;
    }

    *out             = data->events[data->event_head];
    data->event_head = (uint8_t)((data->event_head + 1U) % RADIO_EVENT_DEPTH);
    --data->event_count;
    return OK;
}

/**
 * @brief 停止设备并释放所有在途事项。
 * @param[in,out] dev 设备。
 * @param[in] deadline_us 停止期限，仅用于接口约定；本实现使用固定短延时。
 * @return OK。
 * @note 即使模式切换失败也把驱动置为停止，后续由 init 重建。
 */
static status_t cmt_stop(radio_dev_t *dev, uint64_t deadline_us)
{
    cmt2300a_data_t *data        = cmt_data(dev);
    const cmt2300a_config_t *cfg = cmt_config(dev);

    (void)deadline_us;
    if (data == NULL || cfg == NULL) {
        return EINVAL;
    }

    cancel_activity(data, cfg, data->last_account_us);
    (void)set_mode(data, cfg, CMT_CMD_STBY, CMT_STATE_STBY);
    data->mode           = CMT_MODE_STOPPED;
    data->next_window_us = 0U;
    return OK;
}

/** @brief 驱动操作表，与 radio_ops_t 一一对应。 */
static const radio_ops_t s_cmt_ops = {
    .init             = cmt_init,
    .caps             = cmt_caps,
    .configure        = cmt_configure,
    .profile_get      = cmt_profile_get,
    .get_phy          = cmt_get_phy,
    .submit_tx        = cmt_submit_tx,
    .open_rx          = cmt_open_rx,
    .set_power_policy = cmt_set_power_policy,
    .idle_until       = cmt_idle_until,
    .get_power_stats  = cmt_get_power_stats,
    .step             = cmt_step,
    .take_event       = cmt_take_event,
    .stop             = cmt_stop};

/**
 * @brief 绑定 CMT2300A 实例。
 * @param[in,out] dev 公开设备对象。
 * @param[in] config 只读配置。
 * @param[in,out] data 运行数据。
 * @return OK 或 EINVAL。
 * @note 不访问硬件；名称未设置时填入 "cmt2300a"。
 */
status_t cmt2300a_bind(radio_dev_t *dev, const cmt2300a_config_t *config,
                       cmt2300a_data_t *data)
{
    if (dev == NULL || config == NULL || data == NULL ||
        config->bus == NULL || config->bus->write_reg == NULL ||
        config->bus->read_reg == NULL || config->bus->write_fifo == NULL ||
        config->bus->read_fifo == NULL || config->bus->delay_us == NULL ||
        config->fixed_payload != CMT2300A_PAYLOAD_BYTES) {
        return EINVAL;
    }

    if (dev->name == NULL) {
        dev->name = "cmt2300a";
    }

    dev->config = config;
    dev->data   = data;
    dev->api    = &s_cmt_ops;
    dev->ready  = false;
    return OK;
}

/**
 * @brief 在 ISR 中锁存芯片中断和硬件计数。
 * @param[in,out] dev 设备。
 * @param[in] irq 中断标志位图。
 * @param[in] ticks 同源捕获计数。
 * @note 只写驱动数据，不调用总线；64 位计数与任务读取通过关中断互斥。
 */
void cmt2300a_irq_isr(radio_dev_t *dev, uint32_t irq, uint64_t ticks)
{
    cmt2300a_data_t *data = cmt_data(dev);

    if (data == NULL) {
        return;
    }

    uint32_t key = os_lock();

    data->irq_flags |= irq;
    data->irq_ticks = ticks;
    ++data->irq_count;
    os_unlock(key);
}
