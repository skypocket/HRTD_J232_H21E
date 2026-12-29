/**
 * @file store.h
 * @brief 双元数据区事务存储
 * @details 使用 Meta A/B 两个分区交替提交单条最新记录：先擦除非活动区、写正文，
 *          最后写入带魔数、提交标记和 CRC 的记录头。掉电后按最高有效代恢复，
 *          旧的有效记录仍可回退。当前面向参数、版本记录的最小可用实现。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#ifndef STORE_H
#define STORE_H

#include "device/status.h"
#include "flash_map.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** @brief 记录状态。 */
typedef enum {
    STORE_STATE_IDLE      = 0, /**< 未开始或未恢复。 */
    STORE_STATE_WRITING   = 1, /**< 正在写入候选区。 */
    STORE_STATE_COMMITTED = 2, /**< 已提交且可读。 */
    STORE_STATE_ARCHIVED  = 3, /**< 已归档（当前仅内存标记）。 */
    STORE_STATE_ABORTED   = 4  /**< 本次写入已取消。 */
} store_state_t;

/** @brief 事务存储实例。 */
typedef struct {
    flash_map_t *map;       /**< 已绑定介质的分区表。 */
    uint8_t active_bank;    /**< 当前有效记录所在区：0=A，1=B。 */
    bool active_valid;      /**< 是否存在有效记录。 */
    uint32_t active_id;     /**< 当前有效记录的生成号。 */
    uint8_t active_kind;    /**< 当前有效记录类型。 */
    uint64_t active_key;    /**< 当前有效记录业务键。 */
    uint32_t active_length; /**< 当前有效记录正文长度。 */
    store_state_t state;    /**< 当前事务状态。 */
    uint8_t txn_bank;       /**< 当前候选区。 */
    uint8_t txn_kind;       /**< 当前记录类型。 */
    uint64_t txn_key;       /**< 当前业务键。 */
    uint32_t txn_length;    /**< 当前正文长度。 */
    uint32_t txn_written;   /**< 已顺序写入的正文长度。 */
    uint32_t txn_id;        /**< 当前候选记录生成号。 */
} store_t;

/**
 * @brief 初始化事务存储，不扫描 Flash。
 * @param[out] store 存储对象。
 * @param[in] map 已绑定介质的分区表，至少包含 Meta A/B。
 * @retval OK 已初始化。
 * @retval EINVAL 参数为空。
 * @note 调用 store_recover() 后才允许 begin/read；重复初始化会丢失内存中的活动记录。
 */
status_t store_init(store_t *store, flash_map_t *map);

/**
 * @brief 扫描 Meta A/B 并恢复最高代有效记录。
 * @param[in,out] store 存储对象。
 * @retval OK 找到有效记录。
 * @retval EAGAIN 两个区都没有有效记录，store 处于空状态。
 * @retval EIO 读取介质失败。
 * @retval EINVAL 参数或分区布局非法。
 * @note 记录头和正文必须全部通过 CRC；部分写入或掉电残留会被忽略。
 */
status_t store_recover(store_t *store);

/**
 * @brief 在非活动区开始一条新记录。
 * @param[in,out] store 存储对象。
 * @param[in] kind 记录类型。
 * @param[in] key 业务键。
 * @param[in] length 正文长度。
 * @param[out] out_id 新记录生成号。
 * @retval OK 目标区已擦除，可以调用 store_write()。
 * @retval EINVAL 参数、长度或 store 状态非法。
 * @retval EBUSY 已有写入中的事务。
 * @retval EIO 擦除失败。
 * @note 新记录只有 commit 后才成为活动记录；begin 会擦除非活动区，因此旧活动记录
 *       仍保留在另一区，掉电时可回退。
 */
status_t store_begin(store_t *store, uint8_t kind, uint64_t key, uint32_t length,
                     uint32_t *out_id);

/**
 * @brief 顺序写入当前事务正文。
 * @param[in,out] store 存储对象。
 * @param[in] id store_begin() 返回的生成号。
 * @param[in] offset 正文相对偏移，必须等于当前连续写入位置。
 * @param[in] data 输入字节。
 * @param[in] length 输入字节数。
 * @retval OK 已写入。
 * @retval EINVAL 事务号、偏移、长度或状态非法。
 * @retval EIO 介质写入失败。
 * @note 当前实现要求正文从偏移 0 连续写入；提交前必须写满 store_begin 指定长度。
 */
status_t store_write(store_t *store, uint32_t id, uint32_t offset,
                     const void *data, size_t length);

/**
 * @brief 写入记录头并提交当前事务。
 * @param[in,out] store 存储对象。
 * @param[in] id 事务生成号。
 * @retval OK 已提交，活动记录切换成功。
 * @retval EINVAL 事务号不匹配或正文未写满。
 * @retval EIO CRC 计算、读回或头部写入失败。
 * @note 记录头最后写入，包含魔数、提交标记和 CRC；写入前掉电不会产生有效记录。
 */
status_t store_commit(store_t *store, uint32_t id);

/**
 * @brief 取消当前未提交事务。
 * @param[in,out] store 存储对象。
 * @param[in] id 事务生成号。
 * @retval OK 已取消。
 * @retval EINVAL 事务号不匹配或当前不在写入状态。
 * @note 已写入非活动区的残留数据不会被回收，下一次 begin 会重新擦除该区。
 */
status_t store_abort(store_t *store, uint32_t id);

/**
 * @brief 读取当前有效记录正文。
 * @param[in,out] store 存储对象。
 * @param[in] id 有效记录生成号。
 * @param[in] offset 正文相对偏移。
 * @param[out] out 输出区。
 * @param[in] length 读取字节数。
 * @retval OK 已读取。
 * @retval EINVAL 参数、事务号或范围非法。
 * @retval EIO 介质读取失败。
 */
status_t store_read(store_t *store, uint32_t id, uint32_t offset, void *out,
                    size_t length);

/**
 * @brief 查询指定记录的状态和生成号信息。
 * @param[in] store 存储对象。
 * @param[in] id 记录生成号。
 * @param[out] out 状态。
 * @retval OK 已返回状态。
 * @retval EINVAL 参数为空。
 * @retval EAGAIN 当前没有对应的活动、写入或已取消事务。
 */
status_t store_status(const store_t *store, uint32_t id, store_state_t *out);

/**
 * @brief 将当前有效记录标记为归档。
 * @param[in,out] store 存储对象。
 * @param[in] id 有效记录生成号。
 * @retval OK 已标记。
 * @retval EINVAL 参数或事务号不匹配。
 * @note 当前归档状态只保存在 RAM，不写回记录头；重启后仍按已提交记录恢复。
 */
status_t store_mark_archived(store_t *store, uint32_t id);

/**
 * @brief 推进存储后台工作。
 * @param[in,out] store 存储对象。
 * @param[in] now_us 当前时间。
 * @param[in] budget 本次预算。
 * @return 下一工作期限；当前同步实现始终返回 UINT64_MAX。
 * @note 保留设计中的步进接口，供后续异步 Flash 队列接入。
 */
uint64_t store_step(store_t *store, uint64_t now_us, unsigned budget);

#endif
