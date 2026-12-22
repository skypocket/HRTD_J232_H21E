/**
 * @file test_auth.c
 * @brief 基于设计字节向量的认证回归
 * @details 利用 Windows CNG 计算独立 HMAC，核对 MCU 协议层构造的字节序和标签选择。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "auth.h"
#include "auth_mbedtls.h"

#include <assert.h>
#include <string.h>
#include <windows.h>
#include <bcrypt.h>

/**
 * @brief 用 CNG 独立计算测试用 HMAC-SHA-256，交付前十六字节。
 * @param[in] key 设计提供的 32 字节测试密钥。
 * @param[in] bytes 向量认证输入。
 * @param[in] length 输入长度。
 * @param[out] tag 完整计算成功后写入。
 * @return 算法调用成功时为 true。
 */
static bool calculate_hmac(const uint8_t *key, const uint8_t *bytes, size_t length, uint8_t *tag)
{
    BCRYPT_ALG_HANDLE algorithm = NULL;
    BCRYPT_HASH_HANDLE hash = NULL;
    uint8_t digest[32];
    uint8_t target[AUTH_TAG_BYTES];
    NTSTATUS status = BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM,
                                                   NULL, BCRYPT_ALG_HANDLE_HMAC_FLAG);

    if (!BCRYPT_SUCCESS(status)) {
        return false;
    }

    status = BCryptCreateHash(algorithm, &hash, NULL, 0U, (PUCHAR)key, AUTH_KEY_BYTES, 0U);
    if (BCRYPT_SUCCESS(status)) {
        status = BCryptHashData(hash, (PUCHAR)bytes, (ULONG)length, 0U);
        if (BCRYPT_SUCCESS(status)) {
            status = BCryptFinishHash(hash, digest, sizeof(digest), 0U);
        }

        assert(BCRYPT_SUCCESS(BCryptDestroyHash(hash)));
    }

    assert(BCRYPT_SUCCESS(BCryptCloseAlgorithmProvider(algorithm, 0U)));
    if (!BCRYPT_SUCCESS(status)) {
        return false;
    }

    memcpy(tag, digest, AUTH_TAG_BYTES);
    assert(auth_mbedtls_hmac(key, bytes, length, target));
    assert(memcmp(tag, target, sizeof(target)) == 0);
    return true;
}

/** @brief 依据设计真实字节向量验证组标签、节点标签和失效共同秒。 */
static void test_plans(void)
{
    static const uint8_t idle[] = {
        0x11, 0x34, 0x12, 0x2a, 0, 0, 0, 0, 0x09, 0x81, 0x67, 0x5f,
        0x69, 0x12, 0x7a, 0xe1, 0x9b, 0x46, 0xd7, 0xee, 0xa1, 0x69, 0xe2, 0x96
    };
    static const uint8_t upload[] = {
        0x11, 0x34, 0x12, 0x2a, 0, 0, 0, 0x11, 5, 0, 0, 0,
        0xf0, 0x25, 0xe6, 0x75, 0x92, 0x79, 0xec, 0x7c, 0xc2, 0x71, 0xff, 0x87,
        0xfe, 0x53, 0xc9, 0x66, 0xe9, 0xe3, 0x49, 0x43, 0x5c, 0xe1, 0x5a, 0x94,
        0x7e, 0xe1, 0x85, 0x65, 0x21, 0x8c, 0x96, 0xb2
    };
    auth_context_t context = { .network = 0x01020304, .session = 0x1234,
                               .time_domain = 0x0605, .round = 42,
                               .node = 1, .hmac = calculate_hmac };
    uint8_t group[AUTH_KEY_BYTES];
    uint8_t node[AUTH_KEY_BYTES];
    auth_plan_t plan;

    for (unsigned int i = 0U; i < AUTH_KEY_BYTES; ++i) {
        group[i] = (uint8_t)i;
    }

    memset(node, 1, sizeof(node));
    assert(auth_verify_plan(&context, group, node, idle, sizeof(idle), &plan));
    assert(plan.mode == 0U && !plan.upload_authorized);
    assert(auth_verify_plan(&context, group, node, upload, sizeof(upload), &plan));
    assert(plan.lease_id == 5U && plan.mask == 1U && plan.upload_authorized);
    node[0] ^= 1U;
    assert(auth_verify_plan(&context, group, node, upload, sizeof(upload), &plan));
    assert(!plan.upload_authorized);
    ++context.round;
    assert(!auth_verify_plan(&context, group, node, upload, sizeof(upload), &plan));
}

/**
 * @brief 验证发送端签名与接收端校验使用相同的认证输入和标签。
 * @note 正文使用 18 字节故障正文，覆盖非零事务、计数器和标签篡改。
 */
static void test_sign_roundtrip(void)
{
    const auth_context_t context = { .network = 0x01020304, .session = 0x1234,
                                     .time_domain = 0x0605, .round = 42,
                                     .node = 1, .hmac = calculate_hmac };
    const auth_address_t address = { .source = 1, .destination = 0, .message_id = 0x5678 };
    uint8_t key[AUTH_KEY_BYTES];
    uint8_t body[18];
    uint8_t message[AUTH_MESSAGE_MAX];
    size_t length = 0U;
    auth_message_t parsed;

    memset(key, 1, sizeof(key));
    for (size_t i = 0U; i < sizeof(body); ++i) {
        body[i] = (uint8_t)(i * 3U);
    }

    assert(auth_sign_message(&context, &address, key, 0x10U, 0x11223344U,
                             0x55667788U, body, (uint16_t)sizeof(body),
                             message, sizeof(message), &length));
    assert(length == AUTH_MESSAGE_HEADER + sizeof(body) + AUTH_TAG_BYTES);
    assert(auth_verify_message(&context, &address, key, message, length, &parsed));
    assert(parsed.opcode == 0x10U && parsed.length == sizeof(body));
    assert(parsed.transaction == 0x11223344U && parsed.counter == 0x55667788U);
    assert(memcmp(parsed.body, body, sizeof(body)) == 0);

    message[length - 1U] ^= 1U;
    assert(!auth_verify_message(&context, &address, key, message, length, &parsed));
}

/** @brief 核对组录波与补发单播归一后的事务和正文，并拒绝破坏的节点标签。 */
static void test_record_vectors(void)
{
    uint8_t group[] = {
        0x12, 0x34, 0x12, 0x2a, 0, 0, 0, 7, 9, 0, 0, 0, 1, 0, 0, 0,
        0x33, 0x22, 0x11, 0, 0x29, 0, 0, 0, 0x15, 0xcd, 0x5b, 0x07, 0x64, 0, 0xc8, 0,
        0xca, 0xc5, 0xf2, 0x14, 0x37, 0xd6, 0x38, 0xd8, 0x14, 0xdd, 0xdc, 0xe6, 0x4e, 0x7f, 0x16, 0xe1,
        0xee, 0x14, 0x80, 0x8a, 0x7e, 0xa4, 0xea, 0xfd, 0x1f, 0x5c, 0x4e, 0x91, 0x46, 0x58, 0x74, 0x0a,
        0xe2, 0x42, 0xf8, 0xb3, 0xc8, 0x06, 0xe0, 0x76, 0x69, 0xda, 0x64, 0x5d, 0x45, 0xe6, 0x24, 0x50
    };
    static const uint8_t single[] = {
        1, 0x30, 0x17, 0, 9, 0, 0, 0, 0x0a, 0, 0, 0, 1, 0, 0, 0,
        0x33, 0x22, 0x11, 0, 5, 6, 0x29, 0, 0, 0, 0x15, 0xcd, 0x5b, 7, 0x64, 0, 0xc8, 0, 0,
        0x96, 0xf8, 0x48, 0x90, 0x23, 0xdd, 0x63, 0x56, 0x88, 0x99, 0xed, 0x34, 0xf3, 0x2f, 0xf3, 0xe3
    };
    const auth_context_t context = { .network = 0x01020304, .session = 0x1234,
                                     .time_domain = 0x0605, .round = 42,
                                     .node = 1, .hmac = calculate_hmac };
    const auth_address_t address = { .source = 0, .destination = 1, .message_id = 11 };
    auth_record_t record;
    auth_message_t message;
    uint8_t key[AUTH_KEY_BYTES];

    memset(key, 1, sizeof(key));
    assert(auth_verify_record(&context, key, group, sizeof(group), &record));
    assert(auth_verify_message(&context, &address, key, single, sizeof(single), &message));
    assert(record.transaction == message.transaction && message.length == AUTH_RECORD_BODY);
    assert(memcmp(record.body, message.body, sizeof(record.body)) == 0);
    group[32] ^= 1U;
    assert(!auth_verify_record(&context, key, group, sizeof(group), &record));
}

/** @brief 执行设计提供的认证向量测试。 @return 测试通过时返回零。 */
int main(void)
{
    test_plans();
    test_sign_roundtrip();
    test_record_vectors();
    return 0;
}
