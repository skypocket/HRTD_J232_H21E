/** @file rescue.h @brief 有线维护复用现有裸帧和暂存区。 */
#ifndef J232_RESCUE_H
#define J232_RESCUE_H
#include "h21e_wire.h"
#include "update.h"
#include <stdbool.h>
enum { RESCUE_HELLO = 0x4f };
typedef struct {
    h21e_uart_rx_t rx;
    bool active;
} rescue_t;
bool rescue_byte(rescue_t *state, uint8_t byte, h21e_record_t *out);
void rescue_window(bool bootable);
#endif
