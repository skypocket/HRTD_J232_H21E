/**
 * @file auth_mbedtls.c
 * @brief 使用 mbedTLS SHA-256 计算 HMAC
 * @details 只调用静态 SHA-256 接口，无堆分配或硬件资源。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "auth_mbedtls.h"

#include "mbedtls/platform_util.h"
#include "mbedtls/sha256.h"
#include <string.h>

enum {
    SHA256_BLOCK = 64U,
    SHA256_DIGEST = 32U,
    HMAC_INNER = 0x36U,
    HMAC_OUTER = 0x5CU
};

/**
 * @brief 初始化一次 SHA-256 并依序送入整块 HMAC 填充和输入正文。
 * @param[in,out] context 已初始化的 mbedTLS 状态。
 * @param[in] pad 64 字节密钥填充块。
 * @param[in] bytes 输入字节。
 * @param[in] length 输入长度。
 * @param[out] digest 32 字节缓冲。
 * @return SHA-256 各阶段成功时为 true。
 */
static bool hash_with_pad(mbedtls_sha256_context *context, const uint8_t *pad,
                          const uint8_t *bytes, size_t length, uint8_t *digest)
{
    return mbedtls_sha256_starts_ret(context, 0) == 0 &&
           mbedtls_sha256_update_ret(context, pad, SHA256_BLOCK) == 0 &&
           mbedtls_sha256_update_ret(context, bytes, length) == 0 &&
           mbedtls_sha256_finish_ret(context, digest) == 0;
}

/**
 * @brief 使用同一块缓存从内填充切换到外填充，发布截断值后清除所有临时材料。
 * @param[in] key 已装配的固定长度密钥。
 * @param[in] bytes 已规范化的 HMAC 输入。
 * @param[in] length 要处理的输入字节数。
 * @param[out] tag 仅成功时写入的认证标签。
 * @return 计算是否成功。
 */
bool auth_mbedtls_hmac(const uint8_t *key, const uint8_t *bytes, size_t length, uint8_t *tag)
{
    mbedtls_sha256_context context;
    uint8_t pad[SHA256_BLOCK];
    uint8_t inner[SHA256_DIGEST];
    uint8_t outer[SHA256_DIGEST];

    memset(pad, HMAC_INNER, sizeof(pad));
    for (size_t i = 0U; i < AUTH_KEY_BYTES; ++i) {
        pad[i] ^= key[i];
    }

    mbedtls_sha256_init(&context);
    bool success = hash_with_pad(&context, pad, bytes, length, inner);

    if (success) {
        for (size_t i = 0U; i < sizeof(pad); ++i) {
            pad[i] ^= HMAC_INNER ^ HMAC_OUTER;
        }

        success = hash_with_pad(&context, pad, inner, sizeof(inner), outer);
    }

    if (success) {
        memcpy(tag, outer, AUTH_TAG_BYTES);
    }

    mbedtls_sha256_free(&context);
    mbedtls_platform_zeroize(pad, sizeof(pad));
    mbedtls_platform_zeroize(inner, sizeof(inner));
    mbedtls_platform_zeroize(outer, sizeof(outer));
    return success;
}
