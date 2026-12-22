/**
 * @file acq_business.h
 * @brief 采集节点最小业务接收处理和应答
 * @details 与 HAL 和具体无线收发窗口解耦：输入为 radio_io 接收视图，输出经发送
 *          回调提交已签名的完整业务消息。当前实现 DATA_RX 认证、重放/事务登记和
 *          VERSION_GET/VERSION_INFO 请求应答，作为后续参数、故障和录波分发的接入点。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#ifndef ACQ_BUSINESS_H
#define ACQ_BUSINESS_H

#include "auth.h"
#include "device/status.h"
#include "middleware/radio_io.h"
#include "priv_ledger.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** @brief 业务模块的节点、网络和密钥配置。 */
typedef struct {
    uint32_t network;    /**< 4 字节网络号。 */
    uint16_t time_domain;/**< 时间域。 */
    uint8_t node;        /**< 本机节点地址 1 至 3。 */
    const uint8_t *key;  /**< AUTH_KEY_BYTES 字节业务密钥，初始化时按值复制。 */
    bool (*hmac)(const uint8_t *key, const uint8_t *bytes, size_t length,
                 uint8_t *tag); /**< HMAC-SHA-256 提供者。 */
    status_t (*arm_pps)(uint16_t time_domain, uint32_t first_second); /**< 可空的台架布防回调；主循环同步执行。 */
} acq_business_cfg_t;

/**
 * @brief 提交一条已签名业务消息的回调。
 * @param[in] context 注册的上下文。
 * @param[in] frame 完整业务消息。
 * @param[in] length 消息长度。
 * @param[in] meta 传输身份，供设备构造空口头。
 * @param[in] now_us 当前本地时间。
 * @return 窗口和发送队列受理结果。
 */
typedef status_t (*acq_business_tx_fn)(void *context, const uint8_t *frame, size_t length,
                                       const radio_tx_meta_t *meta, uint64_t now_us);

/** @brief 业务接收状态和统计。 */
typedef struct {
    priv_ledger_t ledger;   /**< 认证后的重放窗口和事务台账。 */
    acq_business_cfg_t cfg; /**< 本机配置副本。 */
    uint8_t key[AUTH_KEY_BYTES]; /**< 按值保存的业务密钥。 */
    acq_business_tx_fn send;/**< 发送回调，可为空。 */
    void *send_ctx;         /**< 发送回调上下文。 */
    uint32_t response_seq;  /**< 本机所有上行消息共享的消息号和认证计数器。 */
    uint32_t rx_count;      /**< 成功认证并登记的消息数。 */
    uint32_t tx_count;      /**< 已受理的应答数。 */
    uint32_t rejected_count;/**< 认证失败、重放或格式错误次数。 */
} acq_business_t;

/**
 * @brief 分配本机上行认证计数，跳过空口消息号为零的值。
 * @param[in,out] business 已初始化的业务实例，由主循环独占。
 * @return 认证计数，低 16 位用作空口消息号。
 */
uint32_t acq_business_next_uplink(acq_business_t *business);

/**
 * @brief 初始化业务处理实例。
 * @param[out] business 实例。
 * @param[in] cfg 网络、时间域、节点、密钥和 HMAC。
 * @param[in] send 发送回调，可为空；为空时应答被登记为不支持。
 * @param[in] send_ctx 发送回调上下文。
 * @retval OK 已初始化。
 * @retval EINVAL 参数、节点或密钥配置非法。
 * @note 会清空事务台账和统计，并将密钥按值复制到实例。
 */
status_t acq_business_init(acq_business_t *business, const acq_business_cfg_t *cfg,
                           acq_business_tx_fn send, void *send_ctx);

/**
 * @brief 处理一条 radio_io 接收视图。
 * @param[in,out] business 业务实例。
 * @param[in] rx 设备接收视图，调用期间有效。
 * @param[in] now_us 当前本地时间，用于事务保留期限。
 * @retval OK 已处理或明确忽略该帧。
 * @retval EINVAL 参数或 H21E 数据头非法。
 * @retval EAUTH 业务认证失败。
 * @retval EAGAIN 重放、计数器过期或重复事务。
 * @retval EBUSY 事务表已满。
 * @retval EIO 应答签名或提交失败。
 * @note 只解析 frame_type 为 H21E_DATA_RX 的帧；其他类型返回 OK 且不改变统计。
 *       认证通过后先登记事务再执行，应答后写回台账结果。
 */
status_t acq_business_handle_rx(acq_business_t *business, const io_rx_t *rx,
                                uint64_t now_us);

#endif
