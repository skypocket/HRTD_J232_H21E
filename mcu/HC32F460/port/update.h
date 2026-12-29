/** @file update.h @brief HC32F460 独立引导器与应用共享的内部 Flash 布局。 */
#ifndef F460_UPDATE_H
#define F460_UPDATE_H
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#define FW_ICG UINT32_C(0xffffef0e)
enum {
    FW_APP        = 0x8000U,
    FW_SIZE       = 0x20000U,
    FW_STAGE      = 0x28000U,
    FW_BACKUP     = 0x48000U,
    FW_META       = 0x68000U,
    FW_JOURNAL    = 0x72000U,
    FW_ABI        = 0x4a423037U,
    FW_SECTOR     = 8192U,
    FW_TARGET     = 0x4A324634U,
    FW_TAG_OFFSET = 0x400U
};
/** @brief 轮询任务处理单个维护请求，调用前检查节点和租约。
 * @param[in] op 维护操作。 @param[in] body 借用的请求正文。 @param[in] length 正文长度。
 * @param[out] reply 至少 17 字节。 @param[out] size 附加结果长度。 @return 开发协议状态。 */
uint8_t update_command(uint8_t op, const uint8_t *body, size_t length, uint8_t *reply, uint16_t *size);
/** @brief 返回复位请求状态，收到复位答复后由主循环处理。 @return 已接受复位时为真。 */
bool update_reset_pending(void);
/** @brief 判断参数写入是否与 OTA 提交或试运行冲突。 @return 正在切换应用时为真。 */
bool update_parameters_blocked(void);
/** @brief 上电安装已提交镜像，未确认的试运行在下次复位时回退。 @return 可以跳转到应用时为真。 */
bool update_boot(void);
bool update_trial(void);
void update_kick(void);
bool update_health(uint32_t ms, bool sampling_alive, bool link_up);
void update_rescue_mode(bool bootable);
#ifdef OTA_TEST
void update_test_reset(void);
#endif
#endif
