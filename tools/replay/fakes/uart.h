/** @file uart.h @brief 仅供主机回放使用的 SDK 替身，不连接硬件。 */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#define ERRCODE_SUCC 0
typedef int errcode_t;
enum {
    UART_DATA_BIT_8,
    UART_STOP_BIT_1,
    UART_PARITY_NONE,
    UART_FIFO_INT_TX_LEVEL_EQ_0_CHARACTER,
    UART_FIFO_INT_RX_LEVEL_1_4
};
typedef struct {
    unsigned baud_rate, data_bits, stop_bits, parity;
} uart_attr_t;
typedef struct {
    uint8_t *rx_buffer;
    unsigned rx_buffer_size;
} uart_buffer_config_t;
typedef struct {
    unsigned reserved;
} uart_pin_config_t;
typedef struct {
    bool tx_dma_enable;
    unsigned tx_int_threshold;
    bool rx_dma_enable;
    unsigned rx_int_threshold;
} uart_extra_attr_t;
typedef void (*rx_callback_t)(const void *, uint16_t, bool);
extern rx_callback_t test_rx;
extern bool test_dma_fail;
#define uapi_uart_has_pending_transmissions(bus)                       false
#define uapi_uart_rx_fifo_is_empty(bus)                                true
#define uapi_uart_tx_fifo_is_empty(bus)                                true
#define uapi_uart_deinit(bus)                                          ERRCODE_SUCC
#define uapi_uart_init(bus, pins, attr, extra, buffer)                 ((void)(pins), (void)(attr), (void)(extra), (void)(buffer), ERRCODE_SUCC)
#define uapi_uart_register_rx_callback(bus, condition, size, callback) (test_rx = (callback), ERRCODE_SUCC)
#define uapi_uart_set_attr(bus, attr)                                  ((void)(attr), ERRCODE_SUCC)
#define uapi_uart_dma_send(bus, data, size, done)                      (test_dma_fail ? -1 : ((done)((data), (size), ERRCODE_SUCC), ERRCODE_SUCC))
