/** @file hrtd_j232_version.h @brief 三个固件共用的可见版本标识。 */
#ifndef HRTD_J232_VERSION_H
#define HRTD_J232_VERSION_H

/** 编译进固件的版本：语义版本 + 实际编译日期时间。 */
#if defined(HC32F460) && defined(ACQ_UART_TX_COMPARE) && defined(ACQ_RENEW_ON_READ)
#define HRTD_J232_FW_VERSION "v0.7.13-tx2 " __DATE__ " " __TIME__
#elif defined(HC32F460) && defined(ACQ_UART_TX_COMPARE)
#define HRTD_J232_FW_VERSION "v0.7.13-tx " __DATE__ " " __TIME__
#elif defined(HC32F460) && defined(ACQ_POWER_MATRIX) && ACQ_SYSCLK_MHZ == 32
#define HRTD_J232_FW_VERSION "v0.7.12-matrix " __DATE__ " " __TIME__
#elif defined(HC32F460) && defined(ACQ_POWER_MATRIX)
#define HRTD_J232_FW_VERSION "v0.7.8-matrix " __DATE__ " " __TIME__
#elif defined(HC32F460)
#define HRTD_J232_FW_VERSION "v0.7.12 " __DATE__ " " __TIME__
#elif defined(CONFIG_HRTD_J232_ROLE_SERVER)
#define HRTD_J232_FW_VERSION "v0.6.1 " __DATE__ " " __TIME__
#else
#define HRTD_J232_FW_VERSION "v0.6.0 " __DATE__ " " __TIME__
#endif

#endif
