/** @file transfer.c @brief 只读快照按偏移分块，重复读取同一块不推进游标。 */
#include "transfer.h"
#include "j232_endian.h"
#include "sampling.h"
#include "update.h"
#include "settings.h"
#include <string.h>

radio_tx_policy_t transfer_tx_plan(uint8_t opcode, bool queried, bool success, bool spaced,
                                   uint64_t now, io_due_t *due)
{
    radio_tx_policy_t policy = RADIO_RETRY_NONE;
    if (!queried && opcode == J232_OFFER) policy = RADIO_RETRY_NOTICE;
    else if (queried && success && opcode == J232_OFFER) policy = RADIO_RETRY_OFFER;
    else if (queried && success && opcode == J232_READ) policy = RADIO_RETRY_READ;

    /* 通知刚建窗时留出模块准备时间。丢失回执也不能用旧的 800 ms 占位拖住查询。 */
    const bool short_slot = opcode == J232_READ || policy == RADIO_RETRY_OFFER || policy == RADIO_RETRY_NOTICE;
    const uint32_t budget = short_slot ? 180000U : 800000U;
    uint32_t delay = 0U;
    if (spaced && policy != RADIO_RETRY_NONE) delay = policy == RADIO_RETRY_NOTICE ? 20000U : 1500U;
    *due = (io_due_t){.not_before_us = now + delay, .finish_by_us = now + budget};
    return policy;
}

/** @brief 返回纯样本字节数。 @param[in] aux 是否包含同次四路录波。 @return 主通道在前，四路交织在后。 */
static uint32_t total_bytes(bool aux)
{
    return 2U * (BENCH_RECORD_FRAMES + (aux ? AUX_FRAMES * AUX_CHANNELS : 0U));
}

_Static_assert(2U * (BENCH_RECORD_FRAMES + AUX_FRAMES * AUX_CHANNELS) <=
               sizeof(((transfer_t *)0)->served) * 8U * J232_BLOCK, "record bitmap");

/** @brief 验证上传许可或返回升级处理结果。
 * @param[in,out] s 单会话状态。 @param[in] src 借用的快照。 @param[in] session 汇集会话。
 * @param[in] now 本地微秒。 @param[in] m 请求。 @param[out] dst 回复正文。 @param[out] n 正文字节数。 @return 协议状态。 */
static uint8_t execute(transfer_t *s, const transfer_source_t *src, uint16_t session, uint64_t now, const business_message_t *m, uint8_t *dst, uint16_t *n)
{
    const bench_record_t *w = src->wave;
    const uint8_t *p        = m->body;
    if ((s->id || s->closed_id) && now >= s->expiry) *s = (transfer_t){0};
    if (m->opcode == J232_ID_GET || m->opcode == J232_ID_SET) {
        if (s->id || (m->opcode == J232_ID_SET &&
            (src->pending || w->state == BENCH_RECORD_PENDING || update_parameters_blocked()))) return J232_BUSY;
        const uint8_t status = identity_command((uint8_t)m->opcode, p, m->length, dst);
        if (status == J232_OK) *n = J232_ID_STATE;
        return status;
    }
    if (identity_pending()) return J232_BUSY;
    if (m->opcode == J232_GET || m->opcode == J232_SET) {
        if (s->id || (m->opcode == J232_SET && (src->pending || w->state == BENCH_RECORD_PENDING || update_parameters_blocked()))) return J232_BUSY;
        const uint8_t status = settings_command((uint8_t)m->opcode, p, m->length, dst);
        if (status == J232_OK) *n = J232_SETTINGS_BYTES;
        return status;
    }
    if (m->opcode == J232_MONITOR) {
        if (m->length != 0U) return J232_INVALID;
        if (s->id != 0U) return J232_BUSY;
        if (!src->monitor) return J232_UNAVAILABLE;
        src->monitor(dst);
        *n = J232_MONITOR_LEN;
        return J232_OK;
    }
    if (m->opcode == J232_ECHO) {
        if (m->length == 0U || m->length > J232_BLOCK) return J232_INVALID;
        if (s->id != 0U) return J232_BUSY;
        memcpy(dst, p, m->length);
        *n = m->length;
        return J232_OK;
    }
    if (m->opcode == J232_INFO && m->length == 0U) return update_command(J232_INFO, p, 0U, dst, n);
    if ((m->opcode == J232_OFFER || m->opcode == J232_GRANT) && src->pending) return J232_BUSY;
    if (m->opcode == J232_OFFER && m->length == 0U) {
        if (w->state != BENCH_RECORD_COMPLETE || w->saved != BENCH_RECORD_FRAMES) return J232_UNAVAILABLE;
        j232_write_le32(dst, w->consumed_fault);
        j232_write_le32(dst + 4, src->rate);
        j232_write_le32(dst + 8, BENCH_RECORD_FRAMES);
        j232_write_le32(dst + 12, BENCH_RECORD_PRE_FRAMES);
        j232_write_le32(dst + 16, ACQ_AUX_RATE_HZ);
        j232_write_le32(dst + 20, src->aux ? AUX_FRAMES : 0U);
        j232_write_le32(dst + 24, AUX_PRE);
        j232_write_le32(dst + 28, (uint32_t)w->event_tick);
        j232_write_le32(dst + 32, (uint32_t)(w->event_tick >> 32U));
        *n = 36U;
        if (src->aux && src->slow_phase) {
            j232_write_le32(dst + 36U, ACQ_AUX_RATE_HZ / 8U);
            j232_write_le32(dst + 40U, src->slow_phase - 1U);
            *n = 44U;
        }
        return J232_OK;
    }
    if (m->length < 4U) return J232_INVALID;
    const uint32_t id = j232_read_le32(p);
    if (id == 0U) return J232_INVALID;
    if (s->id != 0U && (s->id != id || s->session != session)) return J232_BUSY;
    if (m->opcode == J232_GRANT && m->length == 12U) {
        const uint32_t rec = j232_read_le32(p + 4);
        if (s->maintenance || (s->id && s->record != rec)) return J232_BUSY;
        if (w->state != BENCH_RECORD_COMPLETE || w->saved != BENCH_RECORD_FRAMES || w->consumed_fault != rec ||
            j232_read_le32(p + 8) != total_bytes(src->aux != NULL)) return J232_CHANGED;
        /* Client 提交 CLOSE 即释放路由。若应答丢失，工作台先用原任务恢复路由。 */
        const bool replay = s->closed_id == id && s->closed_session == session &&
                            s->record == rec && s->closed_tick == w->event_tick &&
                            s->aux == (src->aux != NULL);
        if (!s->id && !replay) *s = (transfer_t){0};
        s->record = rec;
        dst[0] = 1U; /* 支持带录波号和时间戳的完整读回确认。 */
        *n = 1U;
        s->aux    = src->aux != NULL;
    } else if (m->opcode == J232_BEGIN) {
        if (s->id && !s->maintenance) return J232_BUSY;
        const uint8_t result = update_command(J232_BEGIN, p, m->length, dst, n);
        if (result != J232_OK) return result;
        s->maintenance = true;
    } else {
        if (m->opcode == J232_CLOSE && m->length == 16U) {
            if (s->maintenance || w->state != BENCH_RECORD_COMPLETE ||
                j232_read_le32(p + 4) != w->consumed_fault ||
                j232_read_le32(p + 8) != (uint32_t)w->event_tick ||
                j232_read_le32(p + 12) != (uint32_t)(w->event_tick >> 32U)) return J232_CHANGED;
            if (!s->id) return s->closed_session == session && s->closed_id == id &&
                               s->record == w->consumed_fault && s->closed_tick == w->event_tick ? J232_OK : J232_DENIED;
            if (s->record != w->consumed_fault || s->aux != (src->aux != NULL)) return J232_CHANGED;
            const uint32_t blocks = (total_bytes(s->aux) + J232_BLOCK - 1U) / J232_BLOCK;
            for (uint32_t i = 0; i < blocks; ++i)
                if (!(s->served[i / 8U] & (1U << (i % 8U)))) return J232_DENIED;
            s->closed_id = id;
            s->closed_session = session;
            s->closed_tick = w->event_tick;
            s->expiry = now + J232_IDLE_US;
            s->id = 0U;
            return J232_OK;
        }
        if (!s->id) return J232_DENIED;
        if (m->opcode == J232_CLOSE && m->length == 4U) {
            *s = (transfer_t){0};
            return J232_OK;
        }
        if (s->maintenance && m->opcode >= J232_WRITE && m->opcode <= J232_RESET) {
            const uint8_t result = update_command((uint8_t)m->opcode, p, m->length, dst, n);
            if (result != J232_OK) return result;
        } else if (!s->maintenance && m->opcode == J232_READ && m->length == 12U) {
            if (w->state != BENCH_RECORD_COMPLETE || w->consumed_fault != s->record ||
                j232_read_le32(p + 4) != s->record || (s->aux && !src->aux)) return J232_CHANGED;
            const uint32_t offset = j232_read_le32(p + 8);
            const uint32_t total  = total_bytes(s->aux);
            if (offset >= total || offset % J232_BLOCK != 0U) return J232_INVALID;
            const uint32_t count = total - offset < J232_BLOCK ? total - offset : J232_BLOCK;
            memcpy(dst, p, 12U);
            for (uint32_t i = 0U; i < count; i += 2U) {
                const uint32_t j     = (offset + i) / 2U;
                const uint16_t value = j < BENCH_RECORD_FRAMES ? w->samples[j] : src->aux[j - BENCH_RECORD_FRAMES];
                j232_write_le16(dst + 12U + i, value);
            }
            const uint32_t block = offset / J232_BLOCK;
            s->served[block / 8U] |= (uint8_t)(1U << (block % 8U));
            *n = (uint16_t)(count + 12U);
        } else
            return J232_INVALID;
    }
    s->session = session;
    s->id      = id;
    s->expiry  = now + J232_IDLE_US;
    return J232_OK;
}

/** @brief 业务主循环调用，错误仅输出状态字节。 @param[in,out] state 会话。 @param[in] src 录波。
 * @param[in] session 会话号。 @param[in] now 单调微秒。 @param[in] msg 消息。 @param[out] out 回复。 @return 回复字节数。 */
uint16_t transfer_handle(transfer_t *state, const transfer_source_t *src, uint16_t session, uint64_t now, const business_message_t *msg, uint8_t *out)
{
    uint16_t n = 0U;
    out[0]     = session == 0U || !msg->transaction || !msg->counter || (msg->length && !msg->body)
                     ? J232_INVALID
                     : execute(state, src, session, now, msg, out + 1, &n);
    return out[0] == J232_OK ? (uint16_t)(n + 1U) : 1U;
}
