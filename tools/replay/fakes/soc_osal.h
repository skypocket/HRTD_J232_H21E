/** @file soc_osal.h @brief 仅供主机回放使用的 SDK 替身，不连接硬件。 */
#pragma once
#define osal_irq_lock()         0U
#define osal_irq_restore(saved) ((void)(saved))
#define osal_msleep(ms)         ((void)(ms))
