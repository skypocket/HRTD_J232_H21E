/** @file j232_transfer.h @brief 开发台架的单节点传输控制。所有多字节字段均为小端。 */
#ifndef J232_TRANSFER_H
#define J232_TRANSFER_H
#include <stdint.h>
#ifndef ACQ_NODE
#define ACQ_NODE 1U
#endif
#if ACQ_NODE < 1 || ACQ_NODE > 3
#error "ACQ_NODE must be 1, 2 or 3"
#endif
enum {
    J232_OFFER       = 0x40,
    J232_GRANT       = 0x41,
    J232_READ        = 0x42,
    J232_CLOSE       = 0x43,
    J232_ECHO        = 0x44, /**< 台架回环，1 至 128 字节，不改变任务归属。 */
    J232_MONITOR     = 0x45, /**< 只读设备状态与五路抽样。 */
    J232_MONITOR_LEN = 128,
    J232_GET         = 0x46, /**< 读取本相采集参数。 */
    J232_SET         = 0x47, /**< 校验并应用整组参数。 */
    J232_SETTINGS_BYTES = 64,
    J232_BEGIN       = 0x48,
    J232_WRITE       = 0x49,
    J232_SEAL        = 0x4a,
    J232_RESET       = 0x4b,
    J232_INFO        = 0x4c,
    J232_RESPONSE    = 0x80,
    J232_BLOCK       = 128,
    J232_IDLE_US     = 10000000U,
    J232_OK          = 0,
    J232_INVALID     = 1,
    J232_BUSY        = 2,
    J232_DENIED      = 3,
    J232_CHANGED     = 4,
    J232_IO          = 5,
    J232_UNAVAILABLE = 6,
    J232_BAD_IMAGE   = 7
};
/** @brief 判断连接单播业务是否走逐块应答路径。 @param[in] op 业务操作码。 @return 仅接受已定义的请求。 */
static inline int j232_transfer_request(uint8_t op)
{
    return (op >= J232_OFFER && op <= J232_SET) || (op >= J232_BEGIN && op <= J232_INFO);
}
#endif
