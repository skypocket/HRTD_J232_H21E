/** @file j232_identity.h @brief 组内按相路由，设备编号用于识别同相换机。 */
#ifndef J232_IDENTITY_H
#define J232_IDENTITY_H
#include "j232_endian.h"
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint8_t node;
    uint16_t group;
    uint16_t device;
} j232_identity_t;

enum { J232_ID_BYTES = 8, J232_ID_STATE = 12, J232_ID_SET_BYTES = 20 };
#define J232_FACTORY_ID {1U, 1U, 1U}

static inline void j232_id_pack(uint8_t *p, j232_identity_t id)
{
    p[0] = 1U;
    p[1] = id.node;
    j232_write_le16(p + 2, id.group);
    j232_write_le16(p + 4, id.device);
    j232_write_le16(p + 6, 0U);
}

static inline bool j232_id_unpack(const uint8_t *p, j232_identity_t *id)
{
    j232_identity_t candidate = {p[1], j232_read_le16(p + 2), j232_read_le16(p + 4)};
    if (p[0] != 1U || !candidate.node || candidate.node > 3U || !candidate.group || !candidate.device ||
        j232_read_le16(p + 6)) return false;
    *id = candidate;
    return true;
}

static inline bool j232_id_equal(j232_identity_t a, j232_identity_t b)
{
    return a.node == b.node && a.group == b.group && a.device == b.device;
}

/** @brief SDK 字节顺序。汇集端相号和设备编号均为零。 */
static inline void j232_address(uint8_t *addr, j232_identity_t id)
{
    addr[0] = 0x02U;
    j232_write_le16(addr + 1, id.group);
    j232_write_le16(addr + 3, id.device);
    addr[5] = id.node;
}

static inline uint8_t j232_peer_node(const uint8_t *addr, uint16_t group)
{
    return group && addr[0] == 0x02U && j232_read_le16(addr + 1) == group &&
        j232_read_le16(addr + 3) && addr[5] <= 3U ? addr[5] : 0U;
}
#endif
