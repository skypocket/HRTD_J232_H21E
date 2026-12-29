/**
 * @file params.h
 * @brief 参数快照、批量提交和掉电保存
 * @details 参数字典由只读 schema 描述，活动值保存在 RAM 快照中。提交时先按当前
 *          修订号并发校验，再校验每个参数的 ID、长度、权限和范围，整批通过后
 *          编码为带 CRC 的记录写入双 Meta 区，成功后才切换活动快照。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版，按设计第 4.4 节最小参数服务建立。
 */
#ifndef PARAMS_H
#define PARAMS_H

#include "device/status.h"
#include "store.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** @brief 参数服务容量上限。 */
enum {
    PARAMS_MAX_COUNT = 16U, /**< 支持的参数字典条目数。 */
    PARAMS_MAX_VALUE = 4U   /**< 单个参数值最大字节数。 */
};

/** @brief 参数值类型。 */
typedef enum {
    PARAM_TYPE_U16 = 1, /**< 无符号 16 位。 */
    PARAM_TYPE_U32 = 2, /**< 无符号 32 位。 */
    PARAM_TYPE_I16 = 3, /**< 有符号 16 位。 */
    PARAM_TYPE_I32 = 4  /**< 有符号 32 位。 */
} param_type_t;

/** @brief 单个参数描述。 */
typedef struct {
    uint16_t id;                  /**< 参数 ID。 */
    uint8_t type;                 /**< param_type_t 值。 */
    uint8_t length;               /**< 值字节数，必须与类型一致。 */
    bool writable;                /**< 是否允许远程修改。 */
    const uint8_t *default_value; /**< 默认值，长度由 length 指定。 */
    int64_t minimum;              /**< 允许最小值。 */
    int64_t maximum;              /**< 允许最大值。 */
} param_desc_t;

/** @brief 只读参数字典。 */
typedef struct {
    uint16_t schema_version;     /**< 参数格式版本，写入持久记录。 */
    const param_desc_t *entries; /**< 参数描述数组。 */
    size_t count;                /**< 参数数量。 */
} param_schema_t;

/** @brief 批量修改的一个参数项。 */
typedef struct {
    uint16_t id;          /**< 参数 ID。 */
    uint32_t length;      /**< 值字节数。 */
    const uint8_t *value; /**< 值指针，只在调用期间借用。 */
} param_change_t;

/** @brief 一次提交的结果。 */
typedef struct {
    status_t status;    /**< 成功为 OK，否则为失败状态。 */
    uint16_t failed_id; /**< 失败参数 ID；整批失败时用于定位。 */
    uint32_t cfg_rev;   /**< 当前或提交后的配置修订号。 */
} param_result_t;

/** @brief 参数服务实例。 */
typedef struct {
    store_t *store;                                     /**< 事务存储对象。 */
    const param_schema_t *schema;                       /**< 参数字典。 */
    uint8_t values[PARAMS_MAX_COUNT][PARAMS_MAX_VALUE]; /**< 活动值快照。 */
    uint32_t cfg_rev;                                   /**< 当前配置修订号。 */
    uint32_t next_op;                                   /**< 提交操作号递增器。 */
    uint32_t last_op;                                   /**< 最近一次提交操作号。 */
    param_result_t last_result;                         /**< 最近一次提交结果。 */
    bool result_valid;                                  /**< last_result 是否可查询。 */
} params_t;

/**
 * @brief 初始化参数服务并加载持久记录或默认值。
 * @param[out] params 参数服务实例。
 * @param[in,out] store 已绑定 Meta A/B 的存储对象。
 * @param[in] schema 只读参数字典，生命周期覆盖 params。
 * @retval OK 已加载持久参数，或使用默认值。
 * @retval EINVAL schema、长度、类型、默认值或 ID 重复等配置非法。
 * @retval EIO 存储恢复或读取失败。
 * @note 持久记录的 schema_version 不匹配时按默认值启动；本函数会调用
 *       store_recover()，调用方不需要先恢复存储。
 */
status_t params_init(params_t *params, store_t *store, const param_schema_t *schema);

/**
 * @brief 读取一个参数值。
 * @param[in] params 参数服务实例。
 * @param[in] id 参数 ID。
 * @param[out] out 输出区。
 * @param[in] capacity 输出区容量。
 * @param[out] out_len 成功时写值长度。
 * @param[out] out_rev 成功时写当前配置修订号。
 * @retval OK 已读取。
 * @retval EINVAL 参数、容量或 ID 非法。
 * @retval EAGAIN 未找到参数。
 */
status_t params_read(const params_t *params, uint16_t id, void *out, size_t capacity,
                     size_t *out_len, uint32_t *out_rev);

/**
 * @brief 原子校验并提交一批参数修改。
 * @param[in,out] params 参数服务实例。
 * @param[in] changes 修改项数组。
 * @param[in] count 修改项数量。
 * @param[in] expected_rev 调用方看到的当前修订号。
 * @param[out] out_op 提交操作号，供 params_result() 查询。
 * @retval OK 已通过校验并持久提交，活动快照已切换。
 * @retval EAGAIN 修订号已变化或存储记录正在提交。
 * @retval EINVAL 参数未找到、只读、长度/范围/类型非法或同一批重复。
 * @retval EIO 写入存储失败，活动快照保持不变。
 * @note 校验失败时 out_op 仍会分配并记录失败结果；调用方可用 params_result()
 *       读取失败参数 ID。存储成功前不会修改当前活动值。
 */
status_t params_submit(params_t *params, const param_change_t *changes, size_t count,
                       uint32_t expected_rev, uint32_t *out_op);

/**
 * @brief 查询一次参数提交结果。
 * @param[in] params 参数服务实例。
 * @param[in] op 提交操作号。
 * @param[out] out 结果。
 * @retval OK 已返回结果。
 * @retval EAGAIN 该操作号不是最近一次提交。
 * @retval EINVAL 参数为空。
 */
status_t params_result(params_t *params, uint32_t op, param_result_t *out);

/**
 * @brief 推进参数服务后台工作。
 * @param[in,out] params 参数服务实例。
 * @param[in] now_us 当前时间。
 * @param[in] budget 本次预算。
 * @return 下一工作期限；当前同步写入实现返回 UINT64_MAX。
 */
uint64_t params_step(params_t *params, uint64_t now_us, unsigned budget);

/**
 * @brief 查询当前 schema 版本和配置修订号。
 * @param[in] params 参数服务实例。
 * @param[out] out_schema_version 当前 schema 版本。
 * @param[out] out_cfg_rev 当前配置修订号。
 * @retval OK 已返回。
 * @retval EINVAL 参数为空。
 */
status_t params_get_revision(const params_t *params, uint16_t *out_schema_version,
                             uint32_t *out_cfg_rev);

#endif
