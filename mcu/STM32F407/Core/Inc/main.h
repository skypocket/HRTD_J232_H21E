/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.h
  * @brief          : Header for main.c file.
  *                   This file contains the common defines of the application.
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2026 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */
/* USER CODE END Header */

/* Define to prevent recursive inclusion -------------------------------------*/
#ifndef __MAIN_H
#define __MAIN_H

#ifdef __cplusplus
extern "C" {
#endif

/* Includes ------------------------------------------------------------------*/
#include "stm32f4xx_hal.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */

/* USER CODE END Includes */

/* Exported types ------------------------------------------------------------*/
/* USER CODE BEGIN ET */

/* USER CODE END ET */

/* Exported constants --------------------------------------------------------*/
/* USER CODE BEGIN EC */

/* USER CODE END EC */

/* Exported macro ------------------------------------------------------------*/
/* USER CODE BEGIN EM */

/* USER CODE END EM */

/* Exported functions prototypes ---------------------------------------------*/
void Error_Handler(void);

/* USER CODE BEGIN EFP */

/* USER CODE END EFP */

/* Private defines -----------------------------------------------------------*/
#define STATUS_LED_Pin GPIO_PIN_2
#define STATUS_LED_GPIO_Port GPIOB
#define RF_GPIO1_Pin GPIO_PIN_7
#define RF_GPIO1_GPIO_Port GPIOE
#define RF_GPIO2_Pin GPIO_PIN_8
#define RF_GPIO2_GPIO_Port GPIOE
#define RF_GPIO3_Pin GPIO_PIN_9
#define RF_GPIO3_GPIO_Port GPIOE
#define RF_CSB_Pin GPIO_PIN_12
#define RF_CSB_GPIO_Port GPIOB
#define RF_SCLK_Pin GPIO_PIN_13
#define RF_SCLK_GPIO_Port GPIOB
#define RF_FCSB_Pin GPIO_PIN_14
#define RF_FCSB_GPIO_Port GPIOB
#define RF_SDIO_Pin GPIO_PIN_15
#define RF_SDIO_GPIO_Port GPIOB
#define H21E_NRST_Pin GPIO_PIN_10
#define H21E_NRST_GPIO_Port GPIOD
#define H21E_WAKE_Pin GPIO_PIN_11
#define H21E_WAKE_GPIO_Port GPIOD
#define H21E_READY_Pin GPIO_PIN_12
#define H21E_READY_GPIO_Port GPIOD

/* USER CODE BEGIN Private defines */

/* USER CODE END Private defines */

#ifdef __cplusplus
}
#endif

#endif /* __MAIN_H */
