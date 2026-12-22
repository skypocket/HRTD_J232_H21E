/**
 * @file config.h
 * @brief F407 认证用 mbedTLS 最小配置
 * @details 选择 STM32CubeF4 分发中的 SHA-256，供 auth_mbedtls.c 构建。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#ifndef MBEDTLS_CONFIG_H
#define MBEDTLS_CONFIG_H

#define MBEDTLS_SHA256_C
#define MBEDTLS_DEPRECATED_REMOVED

#endif
