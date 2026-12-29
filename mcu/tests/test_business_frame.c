/**
 * @file test_business_frame.c
 * @brief 无 MAC 业务帧和紧凑广播格式测试
 * @details 验证业务消息编码/解析、计划长度、上传目标位、录波目标位以及旧标签
 *          帧被拒绝；测试不依赖任何密码库。
 * @version 0.1.0
 * @date 2026-12-23
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-23 初版，替换原 HMAC 向量测试。
 */
#include "business_frame.h"

#include <assert.h>
#include <string.h>

/** @brief 验证业务消息不含标签，解析后字段一致，篡改长度或版本会被拒绝。 */
static void test_message(void)
{
    const uint8_t body[] = {1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U, 9U};
    uint8_t message[BUSINESS_MESSAGE_MAX];
    size_t length             = 0U;
    business_message_t parsed = {0};

    assert(business_message_encode(0x24U, 0x11223344U, 0x55667788U, body,
                                   (uint16_t)sizeof(body), message,
                                   sizeof(message), &length));
    assert(length == BUSINESS_MESSAGE_HEADER + sizeof(body));
    assert(business_message_parse(message, length, &parsed));
    assert(parsed.opcode == 0x24U && parsed.length == sizeof(body));
    assert(parsed.transaction == 0x11223344U && parsed.counter == 0x55667788U);
    assert(memcmp(parsed.body, body, sizeof(body)) == 0);

    message[0] ^= 1U;
    assert(!business_message_parse(message, length, &parsed));
    message[0] ^= 1U;
    message[2] ^= 1U;
    assert(!business_message_parse(message, length, &parsed));
    assert(!business_message_parse(message, length + 16U, &parsed));
}

/** @brief 验证普通计划和上传计划的新长度、目标位和旧标签帧拒绝。 */
static void test_plans(void)
{
    const uint8_t idle[]   = {0x11U, 0x34U, 0x12U, 0x2aU, 0U, 0U, 0U, 0U};
    const uint8_t upload[] = {
        0x11U, 0x34U, 0x12U, 0x2aU, 0U, 0U, 0U, 0x11U, 5U, 0U, 0U, 0U};
    business_context_t context = {
        .session = 0x1234U, .time_domain = 0x0605U, .round = 42U, .node = 1U};
    business_plan_t plan = {0};

    assert(business_plan_parse(&context, idle, sizeof(idle), &plan));
    assert(plan.mode == 0U && plan.mask == 0U && !plan.upload_authorized);
    assert(business_plan_parse(&context, upload, sizeof(upload), &plan));
    assert(plan.lease_id == 5U && plan.mask == 1U && plan.upload_authorized);
    context.node = 2U;
    assert(business_plan_parse(&context, upload, sizeof(upload), &plan));
    assert(!plan.upload_authorized);
    context.node = 1U;
    ++context.round;
    assert(!business_plan_parse(&context, upload, sizeof(upload), &plan));
    --context.round;
    assert(!business_plan_parse(&context, idle, 24U, &plan));
}

/** @brief 验证录波固定 32 字节、本机目标位和事务正文恢复。 */
static void test_record(void)
{
    uint8_t group[] = {
        0x12U, 0x34U, 0x12U, 0x2aU, 0U, 0U, 0U, 7U, 9U, 0U, 0U, 0U,
        1U, 0U, 0U, 0U, 0x33U, 0x22U, 0x11U, 0U, 0x29U, 0U, 0U, 0U,
        0x15U, 0xcdU, 0x5bU, 0x07U, 0x64U, 0U, 0xc8U, 0U};
    const business_context_t context = {
        .session = 0x1234U, .time_domain = 0x0605U, .round = 42U, .node = 1U};
    business_record_t record = {0};

    assert(business_record_parse(&context, group, sizeof(group), &record));
    assert(record.transaction == 9U);
    assert(record.body[0] == 1U && record.body[5] == 0x22U &&
           record.body[8] == 0x05U && record.body[9] == 0x06U);
    assert(!business_record_parse(&context, group, sizeof(group) + 16U, &record));
    group[7] = 6U;
    assert(!business_record_parse(&context, group, sizeof(group), &record));
}

/** @brief 执行业务帧测试。 @return 全部通过时为零。 */
int main(void)
{
    test_message();
    test_plans();
    test_record();
    return 0;
}
