/**
 * @file flash_map.c
 * @brief 内部 Flash 逻辑分区与访问仲裁实现
 * @details 只负责分区几何校验、介质绑定和单请求转发，不包含具体芯片擦写寄存器操作。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#include "flash_map.h"

#include <string.h>

/**
 * @brief 判断两个半开区间是否重叠。
 * @param[in] first_start 第一段起点。
 * @param[in] first_length 第一段长度。
 * @param[in] second_start 第二段起点。
 * @param[in] second_length 第二段长度。
 * @return 两段有交集时为 true。
 */
static bool overlaps(uint32_t first_start, uint32_t first_length,
                     uint32_t second_start, uint32_t second_length)
{
    uint64_t first_end  = (uint64_t)first_start + first_length;
    uint64_t second_end = (uint64_t)second_start + second_length;

    return first_start < second_end && second_start < first_end;
}

/**
 * @brief 校验并登记分区表。
 * @param[out] map 分区表对象。
 * @param[in] areas 静态分区表。
 * @param[in] count 分区数量。
 * @return OK 或 EINVAL。
 */
status_t flash_map_init(flash_map_t *map, const flash_area_t *areas, size_t count)
{
    if (map == NULL || areas == NULL || count == 0U ||
        count > FLASH_MAP_MAX_AREAS) {
        return EINVAL;
    }

    memset(map, 0, sizeof(*map));
    for (size_t i = 0U; i < count; ++i) {
        const flash_area_t *area = &areas[i];
        uint64_t end             = (uint64_t)area->start + area->length;

        if (area->length == 0U || area->erase_unit == 0U ||
            area->start < FLASH_MAP_F407_BASE ||
            end > (uint64_t)FLASH_MAP_F407_BASE + FLASH_MAP_F407_CAPACITY ||
            (area->start % area->erase_unit) != 0U ||
            (area->length % area->erase_unit) != 0U) {
            return EINVAL;
        }

        for (size_t j = 0U; j < i; ++j) {
            if (areas[j].part == area->part ||
                overlaps(areas[j].start, areas[j].length,
                         area->start, area->length)) {
                return EINVAL;
            }
        }
    }

    map->areas = areas;
    map->count = count;
    return OK;
}

/**
 * @brief 绑定物理介质。
 * @param[in,out] map 分区表。
 * @param[in] medium 读/写/擦除回调。
 * @return OK 或 EINVAL。
 */
status_t flash_map_bind(flash_map_t *map, const flash_medium_t *medium)
{
    if (map == NULL || map->areas == NULL || medium == NULL ||
        medium->read == NULL || medium->program == NULL || medium->erase == NULL) {
        return EINVAL;
    }

    map->medium = medium;
    return OK;
}

/**
 * @brief 按编号查找分区。
 * @param[in] map 分区表。
 * @param[in] part 分区编号。
 * @param[out] out 分区副本。
 * @return OK、EINVAL 或 EAGAIN。
 */
status_t flash_area_get(const flash_map_t *map, uint8_t part, flash_area_t *out)
{
    if (map == NULL || out == NULL || map->areas == NULL) {
        return EINVAL;
    }

    for (size_t i = 0U; i < map->count; ++i) {
        if (map->areas[i].part == part) {
            *out = map->areas[i];
            return OK;
        }
    }

    return EAGAIN;
}

/**
 * @brief 检查相对分区偏移和长度。
 * @param[in] area 分区。
 * @param[in] offset 相对偏移。
 * @param[in] bytes 字节数。
 * @return 范围合法时为 true。
 */
bool flash_area_bounds_check(const flash_area_t *area, uint32_t offset, size_t bytes)
{
    if (area == NULL || offset > area->length) {
        return false;
    }

    return bytes <= (size_t)(area->length - offset);
}

/**
 * @brief 校验请求并同步执行一次分区访问。
 * @param[in,out] map 分区表。
 * @param[in] request 访问请求。
 * @param[out] out_op 请求编号。
 * @return OK 表示介质成功；EIO 表示介质失败；其余为参数错误。
 */
status_t flash_area_submit(flash_map_t *map, const flash_area_req_t *request,
                           uint32_t *out_op)
{
    if (map == NULL || request == NULL || out_op == NULL ||
        map->medium == NULL || map->areas == NULL) {
        return EINVAL;
    }

    flash_area_t area = {0};

    if (flash_area_get(map, request->part, &area) != OK ||
        !flash_area_bounds_check(&area, request->offset, request->length)) {
        return EINVAL;
    }

    if (request->operation != FLASH_OP_READ && !area.writable) {
        return EUNSUP;
    }

    uint32_t address = area.start + request->offset;
    bool success     = false;

    switch (request->operation) {
        case FLASH_OP_READ:
            if (request->read_data == NULL) {
                return EINVAL;
            }
            success = map->medium->read(map->medium->ctx, address,
                                        request->read_data, request->length);
            break;
        case FLASH_OP_WRITE:
            if (request->write_data == NULL) {
                return EINVAL;
            }
            success = map->medium->program(map->medium->ctx, address,
                                           request->write_data, request->length);
            break;
        case FLASH_OP_ERASE:
            if ((request->offset % area.erase_unit) != 0U ||
                (request->length % area.erase_unit) != 0U) {
                return EINVAL;
            }
            success = map->medium->erase(map->medium->ctx, address, request->length);
            break;
        default:
            return EINVAL;
    }

    ++map->last_op;
    if (map->last_op == 0U) {
        ++map->last_op;
    }
    map->last_result  = success ? OK : EIO;
    map->result_valid = true;
    *out_op           = map->last_op;
    return map->last_result;
}

/**
 * @brief 查询最近一次分区请求结果。
 * @param[in] map 分区表。
 * @param[in] op 请求编号。
 * @param[out] out 结果。
 * @return OK、EINVAL 或 EAGAIN。
 */
status_t flash_area_result(flash_map_t *map, uint32_t op, status_t *out)
{
    if (map == NULL || out == NULL) {
        return EINVAL;
    }

    if (!map->result_valid || op != map->last_op) {
        return EAGAIN;
    }

    *out = map->last_result;
    return OK;
}
