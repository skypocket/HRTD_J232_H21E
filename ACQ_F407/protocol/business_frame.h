/**
 * @file business_frame.h
 * @brief H21E 业务消息与紧凑广播帧格式
 * @details 业务消息由 12 字节头和正文组成，不含 MAC 标签。紧凑计划和录波授权
 *          也只保留字段本身，接收方仅检查格式、会话、轮次、目标位和重放状态。
 * @version 0.1.0
 * @date 2026-12-23
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版，定义 HMAC 认证帧格式。
 * 2026-12-23 移除 HMAC-SHA-256 标签，改为无认证的业务帧和紧凑广播格式。
 */
#ifndef BUSINESS_FRAME_H
#define BUSINESS_FRAME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    BUSINESS_MESSAGE_HEADER = 12,    /**< 版本、操作码、正文长度、事务号和计数器。 */
    BUSINESS_MESSAGE_MAX = 256,      /**< 单条业务消息的最大线上长度。 */
    BUSINESS_RECORD_BODY = 23,       /**< 录波事务恢复后的通用正文长度。 */
    BUSINESS_PLAN_NORMAL_SIZE = 8,   /**< 普通计划的线格式长度。 */
    BUSINESS_PLAN_UPLOAD_SIZE = 12,  /**< 上传授权的线格式长度。 */
    BUSINESS_RECORD_SIZE = 32        /**< 紧凑录波广播的固定长度。 */
};

/** @brief 紧凑计划或录波解析所需的会话、轮次和本机节点。 */
typedef struct {
    uint16_t session;
    uint16_t time_domain;
    uint32_t round;
    uint32_t node;
} business_context_t;

/** @brief 已解析的业务消息视图。 */
typedef struct {
    uint16_t opcode;
    uint16_t length;
    uint32_t transaction;
    uint32_t counter;
    const uint8_t *body;
} business_message_t;

/** @brief 已解析的紧凑计划字段。 */
typedef struct {
    uint32_t lease_id;
    uint16_t mode;
    uint8_t mask;
    bool upload_authorized;
} business_plan_t;

/** @brief 紧凑录波恢复出的通用录波正文。 */
typedef struct {
    uint32_t transaction;
    uint8_t body[BUSINESS_RECORD_BODY];
    uint8_t reserved; /**< 内存对齐字节，无线正文始终为 BUSINESS_RECORD_BODY 字节。 */
} business_record_t;

/**
 * @brief 解析不含 MAC 的 12 字节业务头并返回借用正文视图。
 * @param[in] bytes 业务消息首地址，调用期间有效。
 * @param[in] length 业务消息字节数。
 * @param[out] message 格式合法时写入；失败时保持原值。
 * @return 版本、长度和正文长度一致时为 true。
 * @note 不执行任何密钥计算；调用者负责重放和事务处理。
 */
bool business_message_parse(const uint8_t *bytes, size_t length, business_message_t *message);

/**
 * @brief 构造不含 MAC 的业务消息。
 * @param[in] opcode 业务操作码。
 * @param[in] transaction 业务事务号。
 * @param[in] counter 本机递增计数器。
 * @param[in] body 业务正文，长度为零时可为空。
 * @param[in] body_length 正文字节数。
 * @param[out] bytes 输出缓冲。
 * @param[in] capacity 输出缓冲容量。
 * @param[out] out_length 成功时写入总长度。
 * @return 参数合法且容量足够时为 true；失败时不保证输出内容。
 */
bool business_message_encode(uint8_t opcode, uint32_t transaction, uint32_t counter,
                             const uint8_t *body, uint16_t body_length,
                             uint8_t *bytes, size_t capacity, size_t *out_length);

/**
 * @brief 解析紧凑计划字段，不校验任何密钥或标签。
 * @param[in] context 当前会话、共同秒和本机节点。
 * @param[in] bytes COMPACT_RX 内从计划类型字节开始的原始广播。
 * @param[in] length 计划字节数，普通计划 8 字节、上传计划 12 字节。
 * @param[out] plan 格式合法时写入；失败时保持原值。
 * @return 会话、轮次、模式、目标位和长度均合法时为 true。
 */
bool business_plan_parse(const business_context_t *context, const uint8_t *bytes,
                         size_t length, business_plan_t *plan);

/**
 * @brief 解析紧凑录波的本机目标位，不校验任何密钥或标签。
 * @param[in] context 当前会话、共同秒和本机节点。
 * @param[in] bytes COMPACT_RX 内从录波类型字节开始的原始广播。
 * @param[in] length 录波字节数，固定 32 字节。
 * @param[out] record 格式和目标位合法时写入；失败时保持原值。
 * @return 可进入事务台账时为 true。
 */
bool business_record_parse(const business_context_t *context, const uint8_t *bytes,
                           size_t length, business_record_t *record);

#endif
