/**
 * @file slot.c
 * @brief 采集侧 PPS 业务动作判定
 * @details 闭锁或漏收计划时由调用者根据 SLOT_NONE 关停相应无线活动。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "slot.h"

#include <stddef.h>
#include <string.h>

enum {
    NODE_MAX          = 3U,
    ROUND_US          = 1000000U,
    UPLINK_A_US       = 50000U,
    UPLINK_SPACING_US = 200000U,
    UPLINK_LENGTH_US  = 150000U,
    PLAN_OPEN_US      = 650000U,
    PLAN_CLOSE_US     = 700000U,
    DATA_OPEN_US      = 710000U,
    UPLOAD_CLOSE_US   = 880000U,
    ACK_OPEN_US       = 890000U,
    DATA_CLOSE_US     = 940000U
};

/**
 * @brief 将授权动作限制在下行子窗，换向间隔无收发动作。
 * @param[in] offset PPS 相对微秒。
 * @param[in] plan 已确认当前轮和本节点目标位的计划。
 * @return 对应子窗动作或 SLOT_NONE。
 */
static slot_action_t planned_action(uint32_t offset, const slot_plan_t *plan)
{
    if (offset < DATA_OPEN_US || offset >= DATA_CLOSE_US) {
        return SLOT_NONE;
    }

    if (plan->mode == SLOT_MODE_COMMAND) {
        return SLOT_COMMAND_RX;
    }

    if (plan->mode != SLOT_MODE_UPLOAD || !plan->upload_authorized ||
        (plan->mask & (plan->mask - 1U)) != 0U) {
        return SLOT_NONE;
    }

    if (offset < UPLOAD_CLOSE_US) {
        return SLOT_UPLOAD_TX;
    }

    return offset >= ACK_OPEN_US ? SLOT_UPLOAD_ACK_RX : SLOT_NONE;
}

/**
 * @brief 固定槽和计划监听不依赖计划，临时窗口同时要求共同秒和掩码匹配。
 * @param[in] node 节点地址。
 * @param[in] time_locked 可信共同时间有效位。
 * @param[in] round 当前共同秒。
 * @param[in] offset_us 相对捕获边沿的时间。
 * @param[in] plan 当前已解析计划。
 * @return 节点可执行的单个动作。
 */
slot_action_t slot_action(uint8_t node, bool time_locked, uint32_t round,
                          uint32_t offset_us, const slot_plan_t *plan)
{
    if (!time_locked || node == 0U || node > NODE_MAX || offset_us >= ROUND_US) {
        return SLOT_NONE;
    }

    uint32_t uplink = UPLINK_A_US + (node - 1U) * UPLINK_SPACING_US;
    uint8_t target  = (uint8_t)(1U << (node - 1U));

    if (offset_us >= uplink && offset_us < uplink + UPLINK_LENGTH_US) {
        return SLOT_UPLINK;
    }

    if (offset_us >= PLAN_OPEN_US && offset_us < PLAN_CLOSE_US) {
        return SLOT_PLAN_RX;
    }

    if (plan == NULL || !plan->valid || plan->round != round || (plan->mask & target) == 0U) {
        return SLOT_NONE;
    }

    return planned_action(offset_us, plan);
}

/** @brief 本轮计划监听窗的起点，微秒。 */
enum {
    SLOT_PLAN_OPEN_US     = 650000U,
    SLOT_PLAN_CLOSE_US    = 700000U,
    SLOT_COMMAND_OPEN_US  = 710000U,
    SLOT_UPLOAD_CLOSE_US  = 880000U,
    SLOT_ACK_OPEN_US      = 890000U,
    SLOT_COMMAND_CLOSE_US = 940000U,
    SLOT_ROUND_US         = 1000000U,
    SLOT_GAP_MIN_MS       = 50U,
    SLOT_GAP_MAX_MS       = 100U
};

/**
 * @brief 在固定槽表中查找本机槽，返回毫秒窗口。
 * @param[in] s 调度状态。
 * @param[out] open_ms 槽起点。
 * @param[out] close_ms 槽终点。
 * @return 本机槽已启用时为 true。
 * @note 只查找条目中 node 与 s->cfg.node 相同的项，不按数组下标猜测。
 */
static bool local_slot(const slot_t *s, uint32_t *open_ms, uint32_t *close_ms)
{
    for (size_t i = 0U; i < sizeof(s->cfg.entries) / sizeof(s->cfg.entries[0]); ++i) {
        const slot_entry_t *entry = &s->cfg.entries[i];

        if (entry->enabled && entry->node == s->cfg.node) {
            *open_ms  = entry->open_ms;
            *close_ms = entry->close_ms;
            return true;
        }
    }

    return false;
}

/**
 * @brief 按当前偏移构造候选窗口，保留半开区间和 PPS 基准。
 * @param[in] base PPS 本地时间。
 * @param[in] now 当前本地时间。
 * @param[in] offset_us 当前 PPS 相对偏移。
 * @param[in] open_us 窗口起点相对 PPS 的微秒。
 * @param[in] close_us 窗口终点相对 PPS 的微秒。
 * @param[in,out] best 已找到的最早窗口。
 * @param[in,out] best_start 已找到窗口的起点。
 * @return 该候选在本轮仍然可执行时为 true。
 * @note 只返回终点尚未经过的窗口；已进入窗口时起点取 now 以保持 now 可被包含。
 */
static bool consider_window(uint64_t base, uint64_t now, uint32_t offset_us,
                            uint32_t open_us, uint32_t close_us,
                            radio_window_t *best, uint64_t *best_start)
{
    uint64_t start = base + open_us;

    if (offset_us >= close_us) {
        return false;
    }

    if (offset_us >= open_us) {
        start = now;
    }

    if (*best_start == 0U || start < *best_start) {
        best->start_us = start;
        best->end_us   = base + close_us;
        *best_start    = start;
        return true;
    }

    return false;
}

/**
 * @brief 校验启动配置中的固定槽、节点地址和帧间隔。
 * @param[in] cfg 配置。
 * @return 配置可用于调度时为 true。
 * @note 三张表必须同时覆盖 A、B、C，节点地址不重复；启用的槽不得重叠。
 */
static bool valid_config(const slot_cfg_t *cfg)
{
    uint8_t seen = 0U;

    if (cfg == NULL || cfg->node < 1U || cfg->node > 3U ||
        cfg->tx_frame_gap_ms < SLOT_GAP_MIN_MS || cfg->tx_frame_gap_ms > SLOT_GAP_MAX_MS) {
        return false;
    }

    for (size_t i = 0U; i < sizeof(cfg->entries) / sizeof(cfg->entries[0]); ++i) {
        const slot_entry_t *entry = &cfg->entries[i];

        if (entry->node < 1U || entry->node > 3U || (seen & (1U << (entry->node - 1U))) != 0U ||
            entry->close_ms <= entry->open_ms || entry->open_ms < 50U ||
            entry->close_ms > 1000U) {
            return false;
        }

        seen |= (uint8_t)(1U << (entry->node - 1U));
    }

    for (size_t i = 0U; i < sizeof(cfg->entries) / sizeof(cfg->entries[0]); ++i) {
        for (size_t j = i + 1U; j < sizeof(cfg->entries) / sizeof(cfg->entries[0]); ++j) {
            const slot_entry_t *left  = &cfg->entries[i];
            const slot_entry_t *right = &cfg->entries[j];

            if (left->enabled && right->enabled &&
                left->open_ms < right->close_ms && right->open_ms < left->close_ms) {
                return false;
            }
        }
    }

    return seen == 0x07U;
}

/**
 * @brief 初始化时隙调度状态。
 * @param[out] s 调度对象。
 * @param[in] slots 固定槽配置。
 * @return OK 或 EINVAL。
 * @note 时间保持无效，直到收到有效 PPS 观测；初始化不访问无线设备。
 */
status_t slot_init(slot_t *s, const slot_cfg_t *slots)
{
    if (s == NULL || !valid_config(slots)) {
        return EINVAL;
    }

    memset(s, 0, sizeof(*s));
    s->cfg = *slots;
    return OK;
}

/**
 * @brief 安装 PPS 观测并控制时隙有效性。
 * @param[in,out] s 调度对象。
 * @param[in] epoch 授时观测。
 * @return OK 或 EINVAL。
 * @note phase_valid 或 second_valid 任一为假都会撤销计划，防止失锁时继续安排时隙发送。
 */
status_t slot_update_pps(slot_t *s, const timing_epoch_t *epoch)
{
    if (s == NULL || epoch == NULL) {
        return EINVAL;
    }

    if (!epoch->phase_valid || !epoch->second_valid) {
        s->time_valid = false;
        s->plan.valid = false;
        return OK;
    }

    s->pps_us     = epoch->pps_mono_us;
    s->round      = epoch->second;
    s->time_valid = true;
    s->plan.valid = false;
    return OK;
}

/**
 * @brief 安装已解析计划，只接受当前共同秒。
 * @param[in,out] s 调度对象。
 * @param[in] plan 已解析计划。
 * @return OK、EINVAL 或 ETIME。
 * @note 计划模式保存在 slot_plan_t，快传还需 upload_authorized。
 */
status_t slot_apply_downlink_plan(slot_t *s, const downlink_plan_t *plan)
{
    if (s == NULL || plan == NULL || !plan->valid) {
        return EINVAL;
    }

    if (!s->time_valid || plan->second != s->round) {
        return ETIME;
    }

    if (plan->mode > SLOT_MODE_UPLOAD || (plan->listen_mask & 0xF8U) != 0U ||
        plan->uploader > 3U) {
        return EINVAL;
    }

    if (plan->mode == SLOT_MODE_UPLOAD &&
        (plan->listen_mask == 0U || (plan->listen_mask & (plan->listen_mask - 1U)) != 0U ||
         plan->uploader == 0U ||
         (plan->listen_mask & (uint8_t)(1U << (plan->uploader - 1U))) == 0U)) {
        return EINVAL;
    }

    s->plan = (slot_plan_t){
        .round             = plan->second,
        .mode              = (slot_mode_t)plan->mode,
        .mask              = plan->listen_mask,
        .valid             = true,
        .upload_authorized = plan->upload_authorized,
        .lease_id          = plan->lease_id,
        .uploader          = plan->uploader};
    return OK;
}

/**
 * @brief 计算本机下一个可执行窗口。
 * @param[in] s 调度对象。
 * @param[in] now_us 当前本地时间。
 * @param[out] out 窗口结果。
 * @return OK、ETIME 或 EINVAL。
 * @note 先查本轮剩余窗口，再查下一轮本机固定槽；多窗口时按起点最早者返回。
 */
status_t slot_plan(const slot_t *s, uint64_t now_us, radio_window_t *out)
{
    if (s == NULL || out == NULL) {
        return EINVAL;
    }

    if (!s->time_valid) {
        return ETIME;
    }

    if (now_us < s->pps_us) {
        return ETIME;
    }

    uint64_t elapsed = now_us - s->pps_us;

    if (elapsed >= SLOT_ROUND_US) {
        return ETIME;
    }

    uint32_t offset     = (uint32_t)elapsed;
    uint32_t open_ms    = 0U;
    uint32_t close_ms   = 0U;
    bool has_slot       = local_slot(s, &open_ms, &close_ms);
    radio_window_t best = {0};
    uint64_t best_start = 0U;

    if (has_slot) {
        (void)consider_window(s->pps_us, now_us, offset, open_ms * 1000U, close_ms * 1000U,
                              &best, &best_start);
    }

    (void)consider_window(s->pps_us, now_us, offset, SLOT_PLAN_OPEN_US, SLOT_PLAN_CLOSE_US,
                          &best, &best_start);

    if (s->plan.valid && (s->plan.mask & (uint8_t)(1U << (s->cfg.node - 1U))) != 0U) {
        if (s->plan.mode == SLOT_MODE_COMMAND) {
            (void)consider_window(s->pps_us, now_us, offset, SLOT_COMMAND_OPEN_US,
                                  SLOT_COMMAND_CLOSE_US, &best, &best_start);
        } else if (s->plan.mode == SLOT_MODE_UPLOAD && s->plan.upload_authorized &&
                   s->plan.mask == (uint8_t)(1U << (s->cfg.node - 1U))) {
            (void)consider_window(s->pps_us, now_us, offset, SLOT_COMMAND_OPEN_US,
                                  SLOT_UPLOAD_CLOSE_US, &best, &best_start);
            (void)consider_window(s->pps_us, now_us, offset, SLOT_ACK_OPEN_US,
                                  SLOT_COMMAND_CLOSE_US, &best, &best_start);
        } else {
            /* 本轮模式不允许本机发送或接收，等待下一轮固定槽。 */
        }
    }

    if (best_start == 0U) {
        if (!has_slot) {
            return ETIME;
        }

        best.start_us = s->pps_us + SLOT_ROUND_US + (uint64_t)open_ms * 1000U;
        best.end_us   = s->pps_us + SLOT_ROUND_US + (uint64_t)close_ms * 1000U;
    }

    best.token      = 0U;
    best.generation = 0U;
    best.mask       = s->plan.valid ? s->plan.mask : 0U;
    *out            = best;
    return OK;
}

/**
 * @brief 判断本机和指定优先级能否在当前窗口发送。
 * @param[in] s 调度对象。
 * @param[in] class_id 报文优先级。
 * @param[in] now_us 当前本地时间。
 * @param[in] airtime_us 预计完整空口时间。
 * @return 可发送时为 true。
 * @note 固定槽和快传发送都要求整个 airtime 落在窗口内；发送间隔由上层按
 *       slot_cfg_t.tx_frame_gap_ms 复核，本函数不修改发送游标。
 */
bool slot_allow_tx(const slot_t *s, io_class_t class_id, uint64_t now_us, uint32_t airtime_us)
{
    if (s == NULL || !s->time_valid || now_us < s->pps_us || airtime_us == 0U) {
        return false;
    }

    uint64_t elapsed = now_us - s->pps_us;

    if (elapsed >= SLOT_ROUND_US) {
        return false;
    }

    uint32_t offset   = (uint32_t)elapsed;
    uint32_t open_ms  = 0U;
    uint32_t close_ms = 0U;

    if (local_slot(s, &open_ms, &close_ms) &&
        offset >= open_ms * 1000U && offset < close_ms * 1000U &&
        (uint64_t)airtime_us <= (uint64_t)close_ms * 1000U - offset) {
        return true;
    }

    if (class_id > IO_CLASS_DATA || !s->plan.valid || s->plan.mode != SLOT_MODE_UPLOAD ||
        !s->plan.upload_authorized || s->plan.mask != (uint8_t)(1U << (s->cfg.node - 1U))) {
        return false;
    }

    return offset >= SLOT_COMMAND_OPEN_US && offset < SLOT_UPLOAD_CLOSE_US &&
           (uint64_t)airtime_us <= (uint64_t)SLOT_UPLOAD_CLOSE_US - offset;
}

/**
 * @brief 撤销当前计划和时间有效性。
 * @param[in,out] s 调度对象。
 * @note 配置和最近发送时刻保留，下一有效 PPS 后可继续调度。
 */
void slot_reset(slot_t *s)
{
    if (s == NULL) {
        return;
    }

    s->time_valid = false;
    s->plan.valid = false;
}
