/** @file settings.c @brief 参数只允许在 OTA 保留区之后的两个独立扇区交替提交。 */
#include "settings.h"
#include "sampling.h"
#include "update.h"
#include "storage_codec.h"
#include "j232_endian.h"
#include "j232_transfer.h"
#include <string.h>
#ifdef OTA_TEST
extern uint8_t test_flash[];
extern bool test_write(uint32_t address, uint32_t word);
extern bool test_erase(uint32_t address);
#define SLOT(addr) (test_flash + (addr))
#else
#include "hc32_ll.h"
#define SLOT(addr) ((const uint8_t *)(uintptr_t)(addr))
_Static_assert(EFM_SECTOR_SIZE == FW_SECTOR, "Unexpected sector size");
#endif
enum {
    SLOT_A = 0x6a000U, SLOT_B = 0x6c000U, SCHEMA = 1U, SEAL = 0x4a503031U,
    CHECK_AT = 8U + CFG_COUNT * 4U, SEAL_AT = CHECK_AT + 4U
};
_Static_assert(SLOT_A >= FW_META + FW_SECTOR && SLOT_B == SLOT_A + FW_SECTOR, "OTA overlap");
_Static_assert(J232_SETTINGS_BYTES == 12U + 4U * CFG_COUNT, "Parameter frame size");
static const uint32_t defaults[CFG_COUNT] = {10, ACQ_ADC_RATE_HZ, 100, 26000000, 0, 270, 130, 15, 20, 20, 80, 80, 0};
static uint32_t current[CFG_COUNT];
static uint32_t saved[CFG_COUNT];
static uint32_t active_slot;
static uint32_t generation;
static uint32_t revision;

uint32_t setting(unsigned index)
{
    return index < CFG_COUNT ? current[index] : 0U;
}

/** @brief 所有字段一起校验，禁止以应用参数改变板级 ADC 时钟。 */
static bool valid(const uint32_t *v)
{
    if (v[CFG_DEAD] > 3600U || v[CFG_RATE] != ACQ_ADC_RATE_HZ || !v[CFG_LATCH] || v[CFG_LATCH] > 65535U ||
        v[CFG_COC] <= 25000000U || v[CFG_COC] >= 27000000U || !v[CFG_LOW] || v[CFG_LOW] >= v[CFG_HIGH] ||
        v[CFG_HIGH] >= 330U || !v[CFG_INTERVAL] || v[CFG_INTERVAL] > 30U || v[CFG_TRIGGER] > 3U) return false;
    for (unsigned i = CFG_VOLT_PP; i <= CFG_CURR_STEP; ++i) if (v[i] > 4095U) return false;
    return v[CFG_VOLT_STEP] && v[CFG_CURR_STEP];
}

/** @brief 按协议固定顺序解包，避免依赖 CPU 对齐和结构体填充。 */
static void unpack(const uint8_t *p, uint32_t *v)
{
    for (unsigned i = 0U; i < CFG_COUNT; ++i) v[i] = j232_read_le32(p + 4U * i);
}
static void pack(uint8_t *p, const uint32_t *v)
{
    for (unsigned i = 0U; i < CFG_COUNT; ++i) j232_write_le32(p + 4U * i, v[i]);
}
static bool intact(const uint8_t *p)
{
    return j232_read_le32(p + SEAL_AT) == SEAL && j232_read_le32(p) == SCHEMA &&
        j232_read_le32(p + CHECK_AT) == ~storage_crc32_update(UINT32_MAX, p, CHECK_AT);
}

void settings_init(void)
{
    active_slot = 0U;
    generation = 0U;
    memcpy(saved, defaults, sizeof(saved));
    for (uint32_t addr = SLOT_A; addr <= SLOT_B; addr += FW_SECTOR) {
        const uint8_t *p = SLOT(addr);
        if (!intact(p)) continue;
        const uint32_t seq = j232_read_le32(p + 4U);
        if (active_slot && seq - generation >= 0x80000000U) continue;
        uint32_t v[CFG_COUNT] = {0};
        unpack(p + 8U, v);
        v[CFG_RATE] = ACQ_ADC_RATE_HZ;
        if (!valid(v)) continue;
        memcpy(saved, v, sizeof(saved));
        generation = seq;
        active_slot = addr;
    }
    memcpy(current, saved, sizeof(current));
    revision = generation;
}

/** @brief 只擦非活动页，先写内容与 CRC，最后写提交字。 */
static bool persist(const uint32_t *values)
{
    const uint32_t addr = active_slot == SLOT_A ? SLOT_B : SLOT_A;
    uint8_t bytes[SEAL_AT + 4U] = {0};
    j232_write_le32(bytes, SCHEMA);
    j232_write_le32(bytes + 4U, revision + 1U);
    pack(bytes + 8U, values);
    j232_write_le32(bytes + CHECK_AT, ~storage_crc32_update(UINT32_MAX, bytes, CHECK_AT));
    j232_write_le32(bytes + SEAL_AT, SEAL);
#ifdef OTA_TEST
    bool ok = test_erase(addr);
#else
    sampling_maintenance(true);
    EFM_REG_Unlock();
    EFM_FWMC_Cmd(ENABLE);
    bool ok = EFM_SectorErase(addr) == LL_OK;
#endif
    for (uint32_t i = 0U; ok && i < sizeof(bytes); i += 4U) {
        const uint32_t word = j232_read_le32(bytes + i);
#ifdef OTA_TEST
        ok = test_write(addr + i, word);
#else
        ok = EFM_ProgramWord(addr + i, word) == LL_OK;
#endif
        if (ok) ok = j232_read_le32(SLOT(addr + i)) == word;
    }
#ifndef OTA_TEST
    EFM_FWMC_Cmd(DISABLE);
    EFM_REG_Lock();
    sampling_maintenance(false);
#endif
    if (!ok || !intact(SLOT(addr))) return false;
    active_slot = addr;
    memcpy(saved, values, sizeof(saved));
    return true;
}

uint8_t settings_command(uint8_t op, const uint8_t *body, uint16_t length, uint8_t *reply)
{
    if (op == J232_SET) {
        if (!body || length != J232_SETTINGS_BYTES || j232_read_le32(body) != SCHEMA) return J232_INVALID;
        const uint32_t action = j232_read_le32(body + 8U);
        if (action > 3U) return J232_INVALID;
        uint32_t v[CFG_COUNT] = {0};
        if (action >= 2U) memcpy(v, defaults, sizeof(v));
        else unpack(body + 12U, v);
        if (!valid(v)) return J232_INVALID;
        const bool change = memcmp(current, v, sizeof(v)) != 0;
        const bool write = (action & 1U) && (!active_slot || memcmp(saved, v, sizeof(v)));
        if (change || write) {
            if (j232_read_le32(body + 4U) != revision) return J232_CHANGED;
            if (write && !persist(v)) return J232_IO;
            memcpy(current, v, sizeof(current));
            ++revision;
        }
    } else if (op != J232_GET || length != 0U) return J232_INVALID;
    const uint32_t flags = (active_slot && !memcmp(current, saved, sizeof(saved)) ? 1U : 0U) |
                           (!memcmp(current, defaults, sizeof(current)) ? 2U : 0U);
    j232_write_le32(reply, SCHEMA);
    j232_write_le32(reply + 4U, revision);
    j232_write_le32(reply + 8U, flags);
    pack(reply + 12U, current);
    return J232_OK;
}
