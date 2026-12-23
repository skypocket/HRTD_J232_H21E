/**
 * @file slot.h
 * @brief PPS 超帧时间判定
 * @details 由业务层在完成授时质量判断和计划解析后传入结果。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#ifndef SLOT_H
#define SLOT_H

#include "device/status.h"
#include "device/time_types.h"
#include "middleware/radio_io.h"

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    SLOT_NONE,
    SLOT_UPLINK,
    SLOT_PLAN_RX,
    SLOT_COMMAND_RX,
    SLOT_UPLOAD_TX,
    SLOT_UPLOAD_ACK_RX
} slot_action_t;

typedef enum {
    SLOT_MODE_IDLE,
    SLOT_MODE_COMMAND,
    SLOT_MODE_UPLOAD
} slot_mode_t;

typedef struct {
    uint32_t round;           /**< 已解析计划的共同秒。 */
    slot_mode_t mode;         /**< 已解码的计划模式。 */
    uint8_t mask;             /**< 位 0 至 2 分别表示 A 至 C。 */
    bool valid;               /**< 仅解析通过、未冲突且截止前收到的计划置位。 */
    bool upload_authorized;   /**< 通过节点授权才允许发送。 */
    uint32_t lease_id;        /**< 快传授权租约号，非快传模式为零。 */
    uint8_t uploader;         /**< 获准上传的节点地址，非快传模式为零。 */
} slot_plan_t;

/** @brief 固定上行槽表项，时间相对本地 PPS 上升沿。 */
typedef struct {
    uint16_t open_ms;  /**< 槽起点，毫秒。 */
    uint16_t close_ms; /**< 槽终点，毫秒，必须大于 open_ms。 */
    uint8_t node;      /**< 对应节点地址 1 至 3。 */
    bool enabled;      /**< 该固定槽是否启用。 */
} slot_entry_t;

/** @brief 时隙调度配置，启动后只读。 */
typedef struct {
    slot_entry_t entries[3]; /**< A、B、C 固定上行槽；节点地址必须与顺序一致。 */
    uint16_t tx_frame_gap_ms;/**< 同设备相邻发送起点间隔，范围 50 至 100 ms。 */
    uint8_t node;            /**< 本机节点地址 1 至 3。 */
} slot_cfg_t;

/** @brief 解析通过并属于本轮的汇聚端下行计划。 */
typedef struct {
    uint32_t second;          /**< 本轮共同秒。 */
    uint8_t mode;             /**< slot_mode_t 值。 */
    uint8_t listen_mask;      /**< 需要保持监听的节点掩码。 */
    uint8_t uploader;         /**< 快传节点地址，非快传为零。 */
    uint32_t lease_id;        /**< 快传租约号。 */
    bool upload_authorized;   /**< 本机是否在目标位中取得上传授权。 */
    bool valid;               /**< 协议层已完成格式和字段检查。 */
} downlink_plan_t;

/** @brief 运行时隙状态，所有时间以本地单调微秒表达。 */
typedef struct {
    slot_cfg_t cfg;          /**< 只读槽配置副本。 */
    uint64_t pps_us;         /**< 当前有效 PPS 边沿的本地时间。 */
    uint32_t round;          /**< 当前 PPS 对应的共同秒。 */
    bool time_valid;         /**< PPS 相位和秒号同时有效。 */
    slot_plan_t plan;        /**< 本轮已解析计划。 */
    uint64_t last_tx_us;     /**< 最近一次允许发送的起点，用于间隔统计。 */
} slot_t;

/**
 * @brief 校验固定槽表与发送间隔并初始化调度状态。
 * @param[out] s 调度对象。
 * @param[in] slots 启动配置，三张固定槽必须按 A、B、C 顺序、互不重叠且节点号正确。
 * @retval OK 已初始化，时间仍无效，等待 slot_update_pps()。
 * @retval EINVAL 配置为空、槽范围非法、节点号重复或间隔不在 50 至 100 ms。
 */
status_t slot_init(slot_t *s, const slot_cfg_t *slots);

/**
 * @brief 安装一个有效 PPS 观测作为新一轮时间基准。
 * @param[in,out] s 调度对象。
 * @param[in] epoch 授时观测；仅 phase_valid 与 second_valid 同时为真时启用时隙。
 * @retval OK 已安装边界；无效观测会撤销计划和待执行窗口但返回 OK。
 * @retval EINVAL 对象为空。
 * @note 失锁时保留本地采样和待上报业务，由上层停止安排发送；时间恢复后完成一次
 *       slot_update_pps() 才会重新给出窗口。
 */
status_t slot_update_pps(slot_t *s, const timing_epoch_t *epoch);

/**
 * @brief 安装协议层已经解析、且属于当前轮的下行计划。
 * @param[in,out] s 调度对象。
 * @param[in] plan 已解析计划。
 * @retval OK 已安装；本机不在掩码内时仍保存计划以便计算休眠窗口。
 * @retval EINVAL 对象为空或计划缺少有效性。
 * @retval ETIME 计划共同秒与当前 PPS 秒不一致，或当前没有有效时基。
 * @note 本函数不做密码学校验，只接受协议层已确认的计划。
 */
status_t slot_apply_downlink_plan(slot_t *s, const downlink_plan_t *plan);

/**
 * @brief 计算当前或下一业务窗口。
 * @param[in] s 调度对象。
 * @param[in] now_us 当前本地单调微秒。
 * @param[out] out 接收窗口；时间无效时保持不变。
 * @retval OK 已给出包含 now_us 的当前窗口或下一窗口。
 * @retval ETIME 当前 PPS 已过期，需要先安装下一 PPS 观测。
 * @retval EINVAL 参数为空。
 * @note 返回窗口使用半开区间，包含本机固定上行、计划监听、命令接收、快传发送或
 *       快传确认中的最早一项；超出一个超帧时返回 ETIME，调用方不得自行推算到下一轮。
 */
status_t slot_plan(const slot_t *s, uint64_t now_us, radio_window_t *out);

/**
 * @brief 检查当前时刻是否允许本机发送以及所需空口时间是否落在窗口内。
 * @param[in] s 调度对象。
 * @param[in] class_id 报文优先级。
 * @param[in] now_us 当前本地单调微秒。
 * @param[in] airtime_us 预计从开始到结束的完整空口时间。
 * @return 时基有效、窗口放行且剩余时间不少于 airtime_us 时为 true。
 * @note 发送起点间隔由收发中间件按 slot_cfg_t.tx_frame_gap_ms 和实施预算复核；
 *       本函数不推进发送游标，不修改 s。
 */
bool slot_allow_tx(const slot_t *s, io_class_t class_id, uint64_t now_us, uint32_t airtime_us);

/**
 * @brief 撤销本地未执行窗口和当前计划，等待下一个有效 PPS。
 * @param[in,out] s 调度对象。
 * @note 保留配置、最近 PPS 时标和 last_tx_us，仅清除时间和计划有效性。
 */
void slot_reset(slot_t *s);

/**
 * @brief 查询采集节点在当前 PPS 偏移的业务动作。
 * @param[in] node 已启用的地址 1 至 3，其他值均关闭业务窗口。
 * @param[in] time_locked 当前 PPS 和模块共同秒均已通过质量判断。
 * @param[in] round PPS 对应的共同秒。
 * @param[in] offset_us 相对于 PPS 边沿的微秒偏移。
 * @param[in] plan 当前已解析计划，可空表示漏收。
 * @return 当前半开区间内允许的业务动作。纯函数，可重入。
 */
slot_action_t slot_action(uint8_t node, bool time_locked, uint32_t round,
                          uint32_t offset_us, const slot_plan_t *plan);

#endif
