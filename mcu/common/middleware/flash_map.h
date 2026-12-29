/**
 * @file flash_map.h
 * @brief 内部 Flash 逻辑分区与访问仲裁
 * @details 分区表只描述几何范围和介质操作回调，不依赖具体芯片寄存器。
 *          F407 板级绑定 HAL Flash 介质后，参数、Boot 和 OTA 共用本接口。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版，按设计第 4.6 节建立最小可测试实现。
 */
#ifndef FLASH_MAP_H
#define FLASH_MAP_H

#include "device/status.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** @brief 分区数量上限和 F407 容量边界。 */
enum {
    FLASH_MAP_MAX_AREAS     = 8U,
    FLASH_MAP_F407_BASE     = 0x08000000U,
    FLASH_MAP_F407_CAPACITY = 0x00100000U
};

/** @brief 逻辑分区编号，按 F407 验证板分区表顺序定义。 */
typedef enum {
    FLASH_PART_BOOT   = 0, /**< Boot 32 KiB。 */
    FLASH_PART_META_A = 1, /**< Meta A 16 KiB。 */
    FLASH_PART_META_B = 2, /**< Meta B 16 KiB。 */
    FLASH_PART_APP    = 3, /**< App 192 KiB。 */
    FLASH_PART_OTA    = 4, /**< OTA 暂存 128 KiB。 */
    FLASH_PART_WAVE   = 5  /**< 波形区 640 KiB。 */
} flash_part_t;

/** @brief 物理介质操作。 */
typedef struct {
    void *ctx;                                                                     /**< 原样传给回调的板级上下文。 */
    bool (*read)(void *ctx, uint32_t address, void *out, size_t length);           /**< 读取。 */
    bool (*program)(void *ctx, uint32_t address, const void *data, size_t length); /**< 写入。 */
    bool (*erase)(void *ctx, uint32_t address, uint32_t length);                   /**< 按扇区擦除。 */
} flash_medium_t;

/** @brief 分区访问方向。 */
typedef enum {
    FLASH_OP_READ  = 0, /**< 读取。 */
    FLASH_OP_WRITE = 1, /**< 写入。 */
    FLASH_OP_ERASE = 2  /**< 擦除。 */
} flash_op_t;

/** @brief 一个逻辑分区的只读几何描述。 */
typedef struct {
    uint8_t part;        /**< flash_part_t 编号。 */
    uint32_t start;      /**< 绝对 Flash 起始地址。 */
    uint32_t length;     /**< 分区字节数。 */
    uint32_t erase_unit; /**< 最小擦除粒度，字节。 */
    bool writable;       /**< 是否允许业务写入。 */
} flash_area_t;

/** @brief 一次分区访问请求。 */
typedef struct {
    uint8_t part;              /**< 目标分区编号。 */
    uint32_t offset;           /**< 相对分区起点偏移。 */
    uint32_t length;           /**< 字节数。 */
    flash_op_t operation;      /**< 读、写或擦除。 */
    uint8_t *read_data;        /**< 读方向输出区。 */
    const uint8_t *write_data; /**< 写方向输入区。 */
} flash_area_req_t;

/** @brief 分区表和已校验几何，供上层查询和提交介质访问。 */
typedef struct {
    const flash_area_t *areas;    /**< 静态分区表指针。 */
    size_t count;                 /**< 分区数量，不超过 FLASH_MAP_MAX_AREAS。 */
    const flash_medium_t *medium; /**< 绑定的物理介质，未绑定前为空。 */
    uint32_t last_op;             /**< 最近一次已完成或失败的请求编号。 */
    status_t last_result;         /**< 最近一次请求结果。 */
    bool result_valid;            /**< last_result 是否可查询。 */
} flash_map_t;

/**
 * @brief 校验并登记分区表，不访问物理介质。
 * @param[out] map 分区表对象。
 * @param[in] areas 静态分区表，生命周期覆盖 map。
 * @param[in] count 分区数量。
 * @retval OK 几何已校验。
 * @retval EINVAL 数量越界、分区重叠、长度为 0 或超出 F407 容量范围。
 * @note 擦除粒度必须非零且分区起点与长度按粒度对齐；不检查运行中的擦写能力。
 */
status_t flash_map_init(flash_map_t *map, const flash_area_t *areas, size_t count);

/**
 * @brief 绑定物理介质回调。
 * @param[in,out] map 已初始化分区表。
 * @param[in] medium 非空的读/写/擦除回调集合。
 * @retval OK 已绑定。
 * @retval EINVAL 参数为空或回调不完整。
 */
status_t flash_map_bind(flash_map_t *map, const flash_medium_t *medium);

/**
 * @brief 按编号查询分区几何。
 * @param[in] map 分区表。
 * @param[in] part 分区编号。
 * @param[out] out 分区副本，失败时保持不变。
 * @retval OK 已找到。
 * @retval EAGAIN 编号不存在。
 * @retval EINVAL 参数为空。
 */
status_t flash_area_get(const flash_map_t *map, uint8_t part, flash_area_t *out);

/**
 * @brief 检查相对分区偏移和长度是否越界。
 * @param[in] area 分区描述。
 * @param[in] offset 相对偏移。
 * @param[in] bytes 字节数。
 * @return 范围完整落在分区内时为 true；指针为空也返回 false。
 * @note 加法使用 64 位，避免 offset 与 bytes 相加溢出。
 */
bool flash_area_bounds_check(const flash_area_t *area, uint32_t offset, size_t bytes);

/**
 * @brief 校验一次分区请求并执行介质操作。
 * @param[in,out] map 已绑定介质的分区表。
 * @param[in] request 访问请求。
 * @param[out] out_op 成功受理时写入请求编号，供 result 查询。
 * @retval OK 请求格式合法且介质已执行；结果通过 flash_area_result() 读取。
 * @retval EINVAL 参数、方向、缓冲区或范围非法。
 * @retval EUNSUP 分区只读或尚未绑定介质。
 * @retval EIO 介质报告执行失败，已记录 last_result。
 * @note 当前实现同步执行介质操作，但返回契约保持与异步请求一致；调用方仍应以
 *       flash_area_result() 的终态为准。
 */
status_t flash_area_submit(flash_map_t *map, const flash_area_req_t *request,
                           uint32_t *out_op);

/**
 * @brief 查询最近一次分区请求结果。
 * @param[in] map 分区表。
 * @param[in] op 请求编号。
 * @param[out] out 结果，失败时保持不变。
 * @retval OK 已返回结果。
 * @retval EAGAIN 编号不是最近一次请求。
 * @retval EINVAL 参数为空。
 */
status_t flash_area_result(flash_map_t *map, uint32_t op, status_t *out);

#endif
