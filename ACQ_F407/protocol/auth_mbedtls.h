/**
 * @file auth_mbedtls.h
 * @brief STM32CubeF4 mbedTLS HMAC 接入
 * @details 供 auth_context_t.hmac 使用，密钥由上层入网配置提供。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#ifndef AUTH_MBEDTLS_H
#define AUTH_MBEDTLS_H

#include "auth.h"

/**
 * @brief 计算 32 字节固定密钥的 HMAC-SHA-256 并保留前 16 字节。
 * @param[in] key 连续 AUTH_KEY_BYTES 字节。
 * @param[in] bytes 输入数据，长度为零时允许为空。
 * @param[in] length 输入字节数。
 * @param[out] tag AUTH_TAG_BYTES 的输出空间，失败时不修改。
 * @return mbedTLS SHA-256 两阶段都成功时为 true。
 * @note 使用独立栈空间，可重入。返回前擦除临时密钥材料。
 */
bool auth_mbedtls_hmac(const uint8_t *key, const uint8_t *bytes, size_t length, uint8_t *tag);

#endif
