/**
 * @file acq_business.c
 * @brief 采集节点最小业务接收处理和应答实现
 * @details DATA_RX 头部解析后构造认证上下文，交由 priv_ledger 完成认证、重放和事务
 *          登记；VERSION_GET 生成固定台架 VERSION_INFO，经发送回调交给无线层。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "acq_business.h"

#include "h21e_wire.h"

#include <string.h>

/** @brief 台架业务常量和操作码。 */
enum {
    BUSINESS_ACK = 0x01U,           /**< 通用业务确认。 */
    BUSINESS_TEST_PPS_ARM = 0x70U,  /**< 台架版共同秒布防。 */
    BUSINESS_VERSION_GET = 0x23U,    /**< 查询版本。 */
    BUSINESS_VERSION_INFO = 0x24U,   /**< 版本应答。 */
    BUSINESS_VERSION_BODY = 28U      /**< 版本应答正文长度。 */
};

/**
 * @brief 读取小端 16 位。
 * @param[in] bytes 两字节。
 * @return 字段值。
 */
static uint16_t read_le16(const uint8_t *bytes)
{
    return (uint16_t)((uint16_t)bytes[0] | ((uint16_t)bytes[1] << 8U));
}

/**
 * @brief 写入小端 16 位。
 * @param[out] bytes 两字节容量。
 * @param[in] value 字段值。
 */
static void write_le16(uint8_t *bytes, uint16_t value)
{
    bytes[0] = (uint8_t)value;
    bytes[1] = (uint8_t)(value >> 8U);
}

/**
 * @brief 写入小端 32 位。
 * @param[out] bytes 四字节容量。
 * @param[in] value 字段值。
 */
static void write_le32(uint8_t *bytes, uint32_t value)
{
    for (unsigned int i = 0U; i < 4U; ++i) {
        bytes[i] = (uint8_t)(value >> (i * 8U));
    }
}

/**
 * @brief 初始化业务处理实例。
 * @param[out] business 实例。
 * @param[in] cfg 配置。
 * @param[in] send 发送回调。
 * @param[in] send_ctx 发送回调上下文。
 * @return OK 或 EINVAL。
 */
status_t acq_business_init(acq_business_t *business, const acq_business_cfg_t *cfg,
                           acq_business_tx_fn send, void *send_ctx)
{
    if (business == NULL || cfg == NULL || cfg->key == NULL || cfg->hmac == NULL ||
        cfg->node < 1U || cfg->node > 3U) {
        return EINVAL;
    }

    memset(business, 0, sizeof(*business));
    business->cfg = *cfg;
    memcpy(business->key, cfg->key, sizeof(business->key));
    business->send = send;
    business->send_ctx = send_ctx;
    priv_ledger_init(&business->ledger);
    return OK;
}

/**
 * @brief 签名应答，并复用地址元数据构造设备发送请求。
 * @param[in,out] business 主循环独占的业务状态，签名前分配非零消息号。
 * @param[in] request 已认证请求的 UART 地址。
 * @param[in] response 操作码、原事务号及借用到回调返回的应答正文。
 * @param[in] now_us 收发中间件当前单调微秒。
 * @return 发送队列受理结果；缺少回调为 EUNSUP，签名异常为 EIO。
 */
static status_t send_response(acq_business_t *business, const radio_tx_meta_t *request,
                              const auth_message_t *response, uint64_t now_us)
{
    if (business->send == NULL) {
        return EUNSUP;
    }

    uint32_t sequence = acq_business_next_uplink(business);

    const auth_context_t auth = {
        .network = business->cfg.network,
        .session = request->session,
        .time_domain = business->cfg.time_domain,
        .round = 0U,
        .node = business->cfg.node,
        .hmac = business->cfg.hmac
    };
    const auth_address_t address = {
        .source = business->cfg.node,
        .destination = request->source,
        .message_id = (uint16_t)sequence
    };
    uint8_t message[AUTH_MESSAGE_MAX];
    size_t length = 0U;

    if (!auth_sign_message(&auth, &address, business->key, (uint8_t)response->opcode,
                           response->transaction, sequence, response->body,
                           response->length, message, sizeof(message), &length)) {
        return EIO;
    }

    const radio_tx_meta_t meta = {
        .session = request->session,
        .source = business->cfg.node,
        .destination = request->source,
        .message_id = (uint16_t)sequence
    };
    return business->send(business->send_ctx, message, length, &meta, now_us);
}

/**
 * @brief 共用上行计数，使周期状态、应答和台架命令的消息号按同一顺序分配。
 * @param[in,out] business 已初始化的主循环业务实例。
 * @return 低 16 位非零的下一认证计数。
 */
uint32_t acq_business_next_uplink(acq_business_t *business)
{
    if ((uint16_t)++business->response_seq == 0U) {
        ++business->response_seq;
    }
    return business->response_seq;
}

/**
 * @brief 按原请求事务号返回台架版本，也保持既有的应答线格式。
 * @param[in,out] business 非空业务对象。
 * @param[in] request 非空已认证请求地址。
 * @param[in] transaction 原事务号。
 * @param[in] now_us 收发中间件当前单调微秒。
 * @return 版本应答签名或提交的结果。
 */
static status_t send_version_info(acq_business_t *business, const radio_tx_meta_t *request,
                                  uint32_t transaction, uint64_t now_us)
{
    uint8_t body[BUSINESS_VERSION_BODY] = { 0 };
    write_le32(body, 0x00020000U);
    write_le32(body + 4U, 0x00000407U);
    write_le32(body + 8U, 1U);
    memcpy(body + 12U, "HRTDJ232", 8U);
    body[20] = 1U;
    write_le16(body + 21U, 1U);
    const auth_message_t response = {
        .opcode = BUSINESS_VERSION_INFO, .transaction = transaction,
        .body = body, .length = sizeof(body)
    };
    return send_response(business, request, &response, now_us);
}

/**
 * @brief 按台架协议执行已认证的布防请求，再返回普通业务 ACK。
 * @param[in,out] business 非空业务对象，布防回调在当前主循环同步执行。
 * @param[in] request 请求地址，只接受汇集端寻址到本机。
 * @param[in] message 已认证命令，正文须含时间域与首秒号共六字节。
 * @param[in] now_us 收发中间件当前单调微秒。
 * @param[out] operation 写入业务执行结果，供事务台账记录。
 * @return ACK 的签名或提交结果。
 */
static status_t handle_pps_arm(acq_business_t *business, const radio_tx_meta_t *request,
                               const auth_message_t *message, uint64_t now_us,
                               status_t *operation)
{
    *operation = EINVAL;
    if (request->source == 0U && request->destination == business->cfg.node &&
        message->length == 6U) {
        uint32_t second = (uint32_t)read_le16(message->body + 2U) |
                          ((uint32_t)read_le16(message->body + 4U) << 16U);
        *operation = business->cfg.arm_pps(read_le16(message->body), second);
    }

    uint8_t body[8] = { BUSINESS_TEST_PPS_ARM, 0U };
    body[1] = (uint8_t)(*operation != OK);
    write_le16(body + 2U, (uint16_t)*operation);
    const auth_message_t response = {
        .opcode = BUSINESS_ACK, .transaction = message->transaction,
        .body = body, .length = sizeof(body)
    };
    return send_response(business, request, &response, now_us);
}

/**
 * @brief 分发已登记事务，并分别记录业务执行结果和应答受理情况。
 * @param[in,out] business 非空主循环业务对象。
 * @param[in] request 通过认证的 UART 元数据。
 * @param[in] message 通过认证且尚未执行的指令。
 * @param[in] now_us 收发中间件当前单调微秒。
 * @return 应答提交错误；未启用的命令只记台账并返回 OK。
 */
static status_t dispatch_message(acq_business_t *business, const radio_tx_meta_t *request,
                                 const auth_message_t *message, uint64_t now_us)
{
    status_t operation = EUNSUP;
    status_t reply = EUNSUP;
    if (message->opcode == BUSINESS_VERSION_GET) {
        reply = send_version_info(business, request, message->transaction, now_us);
        operation = reply;
    } else if (message->opcode == BUSINESS_TEST_PPS_ARM && business->cfg.arm_pps != NULL &&
               business->send != NULL) {
        reply = handle_pps_arm(business, request, message, now_us, &operation);
    }
    if (reply == OK) {
        ++business->tx_count;
    }
    (void)priv_ledger_complete(&business->ledger, request->source, message->transaction,
                               (uint8_t)(operation != OK), (uint16_t)operation, 0U);
    return reply == EUNSUP ? OK : reply;
}

/**
 * @brief 处理一条设备接收视图。
 * @param[in,out] business 业务实例。
 * @param[in] rx 接收视图。
 * @param[in] now_us 当前时间。
 * @return OK、EINVAL、EAUTH、EAGAIN、EBUSY 或 EIO。
 */
status_t acq_business_handle_rx(acq_business_t *business, const io_rx_t *rx,
                                uint64_t now_us)
{
    if (business == NULL || rx == NULL) {
        return EINVAL;
    }

    if (rx->frame_type != H21E_DATA_RX) {
        return OK;
    }

    if (rx->data == NULL || rx->len < H21E_RX_HEADER) {
        ++business->rejected_count;
        return EINVAL;
    }

    uint16_t session = read_le16(rx->data);
    uint8_t source = rx->data[2];
    uint8_t destination = rx->data[3];
    uint16_t message_id = read_le16(rx->data + 4U);
    uint16_t data_length = read_le16(rx->data + 6U);

    if (data_length < H21E_BUSINESS_MIN ||
        data_length > (uint16_t)(rx->len - H21E_RX_HEADER)) {
        ++business->rejected_count;
        return EINVAL;
    }

    const auth_context_t auth = {
        .network = business->cfg.network,
        .session = session,
        .time_domain = business->cfg.time_domain,
        .round = 0U,
        .node = business->cfg.node,
        .hmac = business->cfg.hmac
    };
    const auth_address_t address = {
        .source = source,
        .destination = destination,
        .message_id = message_id
    };
    auth_message_t message;

    status_t status = priv_ledger_accept(&business->ledger, &auth, &address,
                                         business->key, rx->data + H21E_RX_HEADER,
                                         data_length, now_us, now_us + 5000000U,
                                         &message);
    if (status != OK) {
        ++business->rejected_count;
        return status;
    }

    ++business->rx_count;

    const radio_tx_meta_t request = {
        .session = session, .source = source, .destination = destination, .message_id = message_id
    };
    return dispatch_message(business, &request, &message, now_us);
}
