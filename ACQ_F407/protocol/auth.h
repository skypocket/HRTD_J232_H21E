/**
 * @file auth.h
 * @brief MCU 侧业务与紧凑广播认证接口
 * @details 由调用者从入网配置取得方向密钥，并向已经认证的对象应用重放和事务去重。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#ifndef AUTH_H
#define AUTH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    AUTH_KEY_BYTES = 32,
    AUTH_TAG_BYTES = 16,
    AUTH_MESSAGE_HEADER = 12,
    AUTH_MESSAGE_MAX = 256,
    AUTH_RECORD_BODY = 23
};

/** @brief 对指定字节串计算 HMAC-SHA-256 前 16 字节。失败不得发布认证结果。 */
typedef bool (*auth_hmac_t)(const uint8_t *key, const uint8_t *bytes, size_t length, uint8_t *tag);

typedef struct {
    uint32_t network;
    uint16_t session;
    uint16_t time_domain;
    uint32_t round;
    uint32_t node;
    auth_hmac_t hmac;
} auth_context_t;

typedef struct {
    uint8_t source;
    uint8_t destination;
    uint16_t message_id;
} auth_address_t;

typedef struct {
    uint16_t opcode;
    uint16_t length;
    uint32_t transaction;
    uint32_t counter;
    const uint8_t *body;
} auth_message_t;

typedef struct {
    uint32_t lease_id;
    uint16_t mode;
    uint8_t mask;
    bool upload_authorized;
} auth_plan_t;

typedef struct {
    uint32_t transaction;
    uint8_t body[AUTH_RECORD_BODY];
    uint8_t reserved; /**< 内存对齐字节，无线正文始终为 AUTH_RECORD_BODY 字节。 */
} auth_record_t;

/**
 * @brief 校验通用 12 字节业务头及正文，返回借用的正文视图。
 * @param[in] context 已装配的网络号、会话号和 HMAC 提供者。
 * @param[in] address 已由传输层过滤的地址和消息编号。
 * @param[in] key 此操作码及方向对应的 32 字节密钥。
 * @param[in] bytes 通用消息视图，由调用者持有。
 * @param[in] length 原始消息长度。
 * @param[out] message 认证成功后发布。失败不修改。
 * @return 格式和认证均通过时为 true。调用者负责重放和事务处理。
 */
bool auth_verify_message(const auth_context_t *context, const auth_address_t *address,
                          const uint8_t *key, const uint8_t *bytes, size_t length,
                          auth_message_t *message);

/**
 * @brief 构造带认证标签的通用业务消息。
 * @param[in] context 已装配的网络号、会话号和 HMAC 提供者。
 * @param[in] address 传输层地址及消息编号，与接收方核对值一致。
 * @param[in] key 本方向使用的 32 字节业务密钥。
 * @param[in] opcode 业务操作码。
 * @param[in] transaction 业务事务号，重试时保持不变。
 * @param[in] counter 本机递增计数器，调用者维护。
 * @param[in] body 业务正文，可为空。
 * @param[in] body_length 正文字节数，最大 AUTH_MESSAGE_MAX-HEADER-TAG。
 * @param[out] bytes 输出消息，长度至少为 12+body_length+16。
 * @param[in] capacity 输出区字节数。
 * @param[out] out_length 成功时写入完整消息长度。
 * @retval true 头、正文和标签已完整写入输出区。
 * @retval false 参数超限、容量不足或 HMAC 计算失败；输出内容不保证有效。
 * @note 与 auth_verify_message() 使用同一认证输入；失败时调用者不得发送输出。
 */
bool auth_sign_message(const auth_context_t *context, const auth_address_t *address,
                       const uint8_t *key, uint8_t opcode, uint32_t transaction,
                       uint32_t counter, const uint8_t *body, uint16_t body_length,
                       uint8_t *bytes, size_t capacity, size_t *out_length);

/**
 * @brief 校验本轮紧凑计划和被选中节点的上传授权。
 * @param[in] context 已取得可信共同秒。否则上层不得调用。
 * @param[in] group_key 32 字节组控制密钥。
 * @param[in] node_key 本机 32 字节下行密钥。
 * @param[in] bytes COMPACT_RX 内的原始广播。
 * @param[in] length 原始广播长度。
 * @param[out] plan 组认证通过后发布；独立授权失败时 upload_authorized 为假。
 * @return 组计划可进入当轮去重逻辑时为 true。
 */
bool auth_verify_plan(const auth_context_t *context, const uint8_t *group_key,
                       const uint8_t *node_key, const uint8_t *bytes, size_t length,
                       auth_plan_t *plan);

/**
 * @brief 验证紧凑录波的本机授权，恢复成与单播补发一致的正文。
 * @param[in] context 当前共同秒、时间域和本机地址。
 * @param[in] node_key 本机 32 字节下行密钥。
 * @param[in] bytes COMPACT_RX 保留的原始广播。
 * @param[in] length 广播长度。
 * @param[out] record 已认证的事务号和通用 RECORD_TRIGGER 正文。
 * @return 认证和格式均通过时为 true。调用者将返回结果查同一个事务台账。
 */
bool auth_verify_record(const auth_context_t *context, const uint8_t *node_key,
                         const uint8_t *bytes, size_t length, auth_record_t *record);

#endif
