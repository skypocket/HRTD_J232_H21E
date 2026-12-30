/** @file adc_config.h @brief F460 双 ADC 采样配置。Keil Define 可覆盖默认值。 */
#ifndef ACQ_F460_ADC_CONFIG_H
#define ACQ_F460_ADC_CONFIG_H

#define ACQ_AUX_RATE_HZ 12800U
#ifndef ACQ_ADC_RATE_HZ
#define ACQ_ADC_RATE_HZ 1000000U
#endif
#if ACQ_ADC_RATE_HZ != 1000000U && ACQ_ADC_RATE_HZ != 500000U && ACQ_ADC_RATE_HZ != 250000U && \
    ACQ_ADC_RATE_HZ != 125000U && ACQ_ADC_RATE_HZ != 25600U && ACQ_ADC_RATE_HZ != 12800U
#error "ACQ_ADC_RATE_HZ must be 1000000, 500000, 250000, 125000, 25600 or 12800"
#endif

#ifndef ACQ_ADC_PGA_ENABLE
#define ACQ_ADC_PGA_ENABLE 1
#endif
#if ACQ_ADC_PGA_ENABLE != 0 && ACQ_ADC_PGA_ENABLE != 1
#error "ACQ_ADC_PGA_ENABLE must be 0 or 1"
#endif
#ifndef ACQ_ADC_PGA_GAIN
#define ACQ_ADC_PGA_GAIN ADC_PGA_GAIN_2
#endif

/* 各档采样率均按 ACQ_SYSCLK_MHZ 选择 CPU 主频。 */
#if ACQ_ADC_RATE_HZ >= 125000U
#define ACQ_ADC_FAST          1
#define ACQ_ADC_SAMPLE_CYCLES 16U
#else
#define ACQ_ADC_FAST          0
#define ACQ_ADC_SAMPLE_CYCLES 56U
#endif
#endif
