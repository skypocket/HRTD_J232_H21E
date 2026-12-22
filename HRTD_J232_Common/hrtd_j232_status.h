/**
 * @file hrtd_j232_status.h
 * @brief HRTD-J232 公共状态码
 * @details H21E 两个角色的公开 API 与主机测试共用该定义。F407 侧等价的设备状态头
 *          保持独立，避免模组工程引入 MCU 设备目录。
 * @version 0.1.0
 * @date 2026-12-16
 * @author HRTD-J232 开发组
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#ifndef HRTD_J232_COMMON_STATUS_H
#define HRTD_J232_COMMON_STATUS_H

/**
 * @brief 跨模块公开返回码。
 * @details OK 表示完成或受理，异步操作的终态仍由事件、结果接口或状态查询给出。
 */
typedef enum {
    OK = 0,     /**< 完成或已受理。 */
    EAGAIN = 1, /**< 暂无数据、尚未就绪或内容尚未完整。 */
    EBUSY = 2,  /**< 资源占用或队列已满。 */
    EINVAL = 3, /**< 参数、长度或状态约束不合法。 */
    EUNSUP = 4, /**< 当前平台不支持。 */
    EIO = 5,    /**< 硬件或介质错误。 */
    ETIME = 6,  /**< 窗口、期限或时序已过。 */
    EAUTH = 7   /**< 认证或完整性检查失败。 */
} status_t;

#endif
