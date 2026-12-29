/** @file settings.h @brief HC32F460 采集参数及双扇区持久化。 */
#ifndef J232_SETTINGS_H
#define J232_SETTINGS_H
#include <stdint.h>
#include <stdbool.h>
#include "j232_identity.h"
j232_identity_t acq_identity(void);
bool identity_pending(void);
uint8_t identity_command(uint8_t op, const uint8_t *body, uint16_t length, uint8_t *reply);
enum {
    CFG_DEAD, CFG_RATE, CFG_LATCH, CFG_COC, CFG_CDC, CFG_HIGH, CFG_LOW, CFG_INTERVAL,
    CFG_VOLT_PP, CFG_CURR_PP, CFG_VOLT_STEP, CFG_CURR_STEP, CFG_TRIGGER, CFG_COUNT
};
/** @brief 读取两个参数副本，在首次采样前调用。 */
void settings_init(void);
/** @brief 主线程读取当前参数。 @param[in] index 参数下标。 @return 已校验的值。 */
uint32_t setting(unsigned index);
/** @brief 读取或修改整组参数。 @param[in] op 读或写命令。 @param[in] body 小端请求。
 * @param[in] length 请求长度。 @param[out] reply 64 字节结果。 @return 业务状态。 */
uint8_t settings_command(uint8_t op, const uint8_t *body, uint16_t length, uint8_t *reply);
#endif
