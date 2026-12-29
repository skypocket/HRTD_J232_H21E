/** @file update.c @brief HC32 开发板 OTA。先备份再覆盖，Flash 状态字只从擦除态写入一次。 */
#include "update.h"
#include "j232_transfer.h"
#include "j232_endian.h"
#include "storage_codec.h"
#include <string.h>
#if ACQ_OTA
#if defined(OTA_TEST)
extern uint8_t test_flash[];
extern bool test_write(uint32_t address, uint32_t word);
extern bool test_erase(uint32_t address);
#define IMAGE(addr) (test_flash + (addr))
#else
#include "hc32_ll.h"
#define IMAGE(addr) ((const uint8_t *)(uintptr_t)(addr))
_Static_assert(EFM_SECTOR_SIZE == FW_SECTOR, "Unexpected flash geometry");
#endif
enum {
    M_LENGTH     = FW_META,
    M_CRC        = FW_META + 4U,
    M_ID         = FW_META + 8U,
    M_READY      = FW_META + 12U,
    M_BACKUP_CRC = FW_META + 16U,
    M_SAVED      = FW_META + 20U,
    M_TRIAL      = FW_META + 24U,
    M_OK         = FW_META + 28U,
    M_REVERTED   = FW_META + 32U,
    M_HEADER     = FW_META + 36U,
    MARK         = 0x2346ace0U
};
static uint32_t s_id;
static uint32_t s_size;
static uint32_t s_crc;
static uint32_t s_done;
static bool s_sealed;
static bool s_reset;

/** @brief 小端读取 Flash。 @param[in] address 内部分区地址。 @return 存储字。 */
static uint32_t word(uint32_t address)
{ return j232_read_le32(IMAGE(address)); }
/** @brief 擦除一个授权扇区。 @param[in] address 对齐的内部地址。 @return 介质操作成功。 */
static bool erase(uint32_t address)
{
    if (address < FW_APP || address > FW_META || address % FW_SECTOR) return false;
#ifdef OTA_TEST
    return test_erase(address);
#else
    EFM_REG_Unlock();
    EFM_FWMC_Cmd(ENABLE);
    const int32_t status = EFM_SectorErase(address);
    EFM_FWMC_Cmd(DISABLE);
    EFM_REG_Lock();
    return status == LL_OK;
#endif
}
/** @brief 重复写入同值不再次编程。 @param[in] address 字地址。 @param[in] value 目标值。 @return 读回一致时为真。 */
static bool program(uint32_t address, uint32_t value)
{
    if (address < FW_APP || address >= FW_META + FW_SECTOR || address % 4U) return false;
    if (word(address) == value) return true;
    if (word(address) != UINT32_MAX) return false;
#ifdef OTA_TEST
    return test_write(address, value);
#else
    EFM_REG_Unlock();
    EFM_FWMC_Cmd(ENABLE);
    const int32_t status = EFM_ProgramWord(address, value);
    EFM_FWMC_Cmd(DISABLE);
    EFM_REG_Lock();
    return status == LL_OK && word(address) == value;
#endif
}
/** @brief 使用存储模块的 IEEE CRC32。 @param[in] base 起点。 @param[in] size 字节数。 @return 校验值。 */
static uint32_t checksum(uint32_t base, uint32_t size)
{
    return ~storage_crc32_update(UINT32_MAX, IMAGE(base), size);
}
/** @brief 校验型号、链接基址、栈顶和 Thumb 复位向量。 @param[in] base 镜像位置。 @param[in] size 字节数。 @return 允许执行时为真。 */
static bool valid(uint32_t base, uint32_t size)
{
    if (size < FW_TAG_OFFSET + 8U || size > FW_SIZE || size % 4U) return false;
    const uint32_t sp = word(base);
    const uint32_t pc = word(base + 4U);
    return sp > 0x1fff8000U && sp <= 0x20027000U && sp % 8U == 0U &&
           (pc & 1U) && pc >= FW_APP + FW_TAG_OFFSET + 8U && pc < FW_APP + size &&
           word(base + FW_TAG_OFFSET) == FW_TARGET && word(base + FW_TAG_OFFSET + 4U) == FW_APP;
}
/** @brief 整区替换，从头重试掉电中断的复制。 @param[in] dst 应用或备份区。 @param[in] src 完整来源。 @param[in] size 有效字节数。 @return 复制成功。 */
static bool replace_image(uint32_t dst, uint32_t src, uint32_t size)
{
    for (uint32_t i = 0U; i < FW_SIZE; i += FW_SECTOR) {
        if (!erase(dst + i)) return false;
        for (uint32_t j = i; j < i + FW_SECTOR && j < size; j += 4U) {
            if (!program(dst + j, word(src + j))) return false;
        }
    }
    return true;
}
/** @brief 上电状态机。提交前保护原应用，覆盖后先试运行，未确认则下次上电回退。 @return 应用可启动。 */
bool update_boot(void)
{
    if (word(M_READY) != MARK || word(M_REVERTED) == MARK) return valid(FW_APP, FW_SIZE);
    const uint32_t len = word(M_LENGTH);
    const uint32_t crc = word(M_CRC);
    const bool header  = word(M_HEADER) == checksum(FW_META, 12U) && len <= FW_SIZE;
    if (word(M_OK) == MARK && header && valid(FW_APP, len) && checksum(FW_APP, len) == crc) return true;
    const bool staged = header && valid(FW_STAGE, len) && checksum(FW_STAGE, len) == crc;
    if (word(M_SAVED) != MARK) {
        if (!staged || !valid(FW_APP, FW_SIZE)) return valid(FW_APP, FW_SIZE);
        const uint32_t old = checksum(FW_APP, FW_SIZE);
        if (!replace_image(FW_BACKUP, FW_APP, FW_SIZE) || checksum(FW_BACKUP, FW_SIZE) != old ||
            !program(M_BACKUP_CRC, old) || !program(M_SAVED, MARK)) {
            /* 原应用尚未擦除，备份失败仍可启动。下次复位重新备份。 */
            return valid(FW_APP, FW_SIZE) && checksum(FW_APP, FW_SIZE) == old;
        }
    }
    if (word(M_TRIAL) == UINT32_MAX && staged) {
        if (replace_image(FW_APP, FW_STAGE, len) && checksum(FW_APP, len) == crc &&
            valid(FW_APP, len) && program(M_TRIAL, MARK)) return true;
    }
    const uint32_t backup_crc = word(M_BACKUP_CRC);
    return valid(FW_BACKUP, FW_SIZE) && checksum(FW_BACKUP, FW_SIZE) == backup_crc &&
           replace_image(FW_APP, FW_BACKUP, FW_SIZE) && checksum(FW_APP, FW_SIZE) == backup_crc &&
           program(M_REVERTED, MARK);
}
/** @brief 识别待确认应用，回退状态不再二次确认。 @return 试运行状态。 */
static bool trial(void)
{
    return word(M_READY) == MARK && word(M_TRIAL) == MARK && word(M_OK) != MARK && word(M_REVERTED) != MARK;
}
/** @brief 主循环确认新应用。 @return 状态字写入成功或无需确认。 */
bool update_confirm(void)
{ return !trial() || program(M_OK, MARK); }
/** @brief 复位请求仅在提交标志落盘后生效。 @return 已提交时为真。 */
bool update_reset_pending(void)
{ return s_reset; }
bool update_parameters_blocked(void)
{
    return s_reset || trial();
}

/** @brief 维护任务逐块接收镜像。 @param[in] op 操作码。 @param[in] p 请求正文。
 * @param[in] length 字节数。 @param[out] reply 返回下一偏移或状态。 @param[out] size 返回长度。 @return 协议状态。 */
uint8_t update_command(uint8_t op, const uint8_t *p, size_t length, uint8_t *reply, uint16_t *size)
{
    if (op == J232_INFO && length == 0U) {
        j232_write_le32(reply, FW_TARGET);
        j232_write_le32(reply + 4, word(M_ID));
        j232_write_le32(reply + 8, word(M_CRC));
        reply[12] = trial() ? 1U : word(M_REVERTED) == MARK ? 3U
                               : word(M_OK) == MARK         ? 2U
                                                            : 0U;
        *size     = 13U;
        return J232_OK;
    }
    if (!p || length < 4U || !j232_read_le32(p)) return J232_INVALID;
    const uint32_t id = j232_read_le32(p);
    if (s_reset) return (op == J232_RESET && id == s_id && length == 4U) ? J232_OK : J232_BUSY;
    if (trial()) return J232_BUSY;
    if (op == J232_BEGIN && length == 16U) {
        const uint32_t len = j232_read_le32(p + 8);
        const uint32_t crc = j232_read_le32(p + 12);
        if (j232_read_le32(p + 4) != FW_TARGET || len < FW_TAG_OFFSET + 8U || len > FW_SIZE || len % 4U) return J232_BAD_IMAGE;
        if (id != s_id || len != s_size || crc != s_crc) {
            s_id     = id;
            s_size   = len;
            s_crc    = crc;
            s_done   = 0U;
            s_sealed = false;
        }
    } else if (id != s_id)
        return J232_DENIED;
    else if (op == J232_WRITE && length > 8U && length <= 8U + J232_BLOCK) {
        const uint32_t offset = j232_read_le32(p + 4);
        const uint32_t n      = (uint32_t)length - 8U;
        if (offset > s_done || offset % J232_BLOCK || n > s_size - offset ||
            (n != J232_BLOCK && offset + n != s_size) || s_sealed) return J232_INVALID;
        if (offset < s_done) {
            if (memcmp(IMAGE(FW_STAGE + offset), p + 8, n)) return J232_CHANGED;
        } else {
            if (offset % FW_SECTOR == 0U && !erase(FW_STAGE + offset)) return J232_IO;
            for (uint32_t i = 0U; i < n; i += 4U) {
                if (!program(FW_STAGE + offset + i, j232_read_le32(p + 8 + i))) return J232_IO;
            }
            s_done += n;
        }
    } else if (op == J232_SEAL && length == 4U) {
        if (s_done != s_size || !valid(FW_STAGE, s_size) || checksum(FW_STAGE, s_size) != s_crc) return J232_BAD_IMAGE;
        s_sealed = true;
    } else if (op == J232_RESET && length == 4U && s_sealed) {
        if (!erase(FW_META) || !program(M_LENGTH, s_size) || !program(M_CRC, s_crc) || !program(M_ID, s_id) ||
            !program(M_HEADER, checksum(FW_META, 12U)) || !program(M_READY, MARK)) return J232_IO;
        s_reset = true;
    } else
        return J232_INVALID;
    j232_write_le32(reply, s_done);
    *size = 4U;
    return J232_OK;
}
#else
bool update_parameters_blocked(void)
{
    return false;
}
bool update_reset_pending(void)
{
    return false;
}
/** @brief 直烧版无引导器，禁止 OTA 擦写。 @param[in] op 请求。 @param[in] p 正文。 @param[in] length 长度。 @param[out] reply 不改写。 @param[out] size 不改写。 @return 不支持。 */
uint8_t update_command(uint8_t op, const uint8_t *p, size_t length, uint8_t *reply, uint16_t *size)
{
    (void)op;
    (void)p;
    (void)length;
    (void)reply;
    (void)size;
    return J232_UNAVAILABLE;
}
#endif
