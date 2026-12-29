/** @file server_install.h @brief 采集侧运行参数。相别和地址由主控上电下发。 */
#ifndef SERVER_INSTALL_H
#define SERVER_INSTALL_H

#ifndef HRTD_J232_AIRTIME_BOUND_US
/** @brief 台架预留的发送时间，单位微秒；需实测校准后用于正式窗口。 */
#define HRTD_J232_AIRTIME_BOUND_US 120000U
#endif

#endif
