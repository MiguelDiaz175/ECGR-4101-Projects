/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.c
  * @brief          : Main program body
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
/* Includes ------------------------------------------------------------------*/
#include "main.h"
#include "usb_device.h"
#include "usbd_cdc_if.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */
#include "usbd_core.h"

/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */

/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */
#define APP_FLASH_END         0x08100000UL   /* End of 1 MB flash          */
#define SRAM1_START           0x20000000UL
#define SRAM1_END             0x20040000UL   /* 256 KB SRAM1               */

/* Requirement 1: how long after reset the bootloader waits for the host to
   send "UPDATE" before launching the installed application on its own. */
#define BOOT_WAIT_TIMEOUT_MS  10000UL

/* What happens once a new image has been fully written:
   0 = stay in the bootloader (blue LD2 blinks) until the User button is
       pressed, then hand off. This matches the lab's success criteria:
       run the Python script, press the User button, see the new firmware.
   1 = hand off to the new application immediately. */
#define LAUNCH_AFTER_UPDATE   0

/* Blink period of LD2 while a freshly written image waits for the button. */
#define READY_BLINK_MS        250UL

/* Bonus B: fast red LD3 blink when the written image failed its CRC check. */
#define CRC_FAIL_BLINK_MS     100UL

/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/
UART_HandleTypeDef hlpuart1;

/* USER CODE BEGIN PV */
extern USBD_HandleTypeDef hUsbDeviceFS;


/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
void SystemClock_Config(void);
static void MX_GPIO_Init(void);
static void MX_LPUART1_UART_Init(void);
/* USER CODE BEGIN PFP */
static uint8_t App_IsValid(void);
static void JumpToApplication(void) __attribute__((noreturn));

/* USER CODE END PFP */

/* Private user code ---------------------------------------------------------*/
/* USER CODE BEGIN 0 */

/* USER CODE END 0 */

/**
  * @brief  The application entry point.
  * @retval int
  */
int main(void)
{
  HAL_Init();
  SystemClock_Config();
  MX_GPIO_Init();
  MX_USB_DEVICE_Init();

  uint32_t bootStartTick = HAL_GetTick();
  uint8_t updateRequested = 0;   /* an update was started since reset      */
  uint8_t updateReady = 0;       /* a complete new image is waiting to run */

  /* Status LEDs: blue LD2 on = bootloader is waiting for an update.
     (Red LD3 is driven from usbd_cdc_if.c when a transfer fails.) */
  HAL_GPIO_WritePin(LD2_GPIO_Port, LD2_Pin, GPIO_PIN_SET);

  while (1)
  {
    uint8_t updateComplete = Bootloader_Task();

    if (Bootloader_UpdateStarted())
    {
      /* A new transfer is erasing/programming flash: whatever image was
         ready before is gone, and the button must not launch a half image. */
      updateRequested = 1;
      updateReady = 0;
      HAL_GPIO_WritePin(LD2_GPIO_Port, LD2_Pin, GPIO_PIN_SET);
    }

    /* Requirement 2: every byte has been written and the flash re-locked. */
    if (updateComplete && App_IsValid())
    {
#if LAUNCH_AFTER_UPDATE
      JumpToApplication();
#else
      updateRequested = 1;
      updateReady = 1;
#endif
    }

    if (updateReady)
    {
      /* Blink LD2: "new firmware written, press the User button". */
      HAL_GPIO_WritePin(LD2_GPIO_Port, LD2_Pin,
          ((HAL_GetTick() / READY_BLINK_MS) & 1U) ? GPIO_PIN_SET : GPIO_PIN_RESET);
    }

    if (Bootloader_CrcFailed())
    {
      /* Bonus B: the image in flash does not match the host's CRC. Its
         vector table has been erased, so it cannot be launched; signal the
         failure until the host sends a new update. */
      HAL_GPIO_WritePin(LD3_GPIO_Port, LD3_Pin,
          ((HAL_GetTick() / CRC_FAIL_BLINK_MS) & 1U) ? GPIO_PIN_SET : GPIO_PIN_RESET);
    }

    uint8_t buttonPressed =
        (HAL_GPIO_ReadPin(B1_GPIO_Port, B1_Pin) == GPIO_PIN_SET);

    /* Requirement 4: the User button launches the freshly written image. */
    if (updateReady && buttonPressed && App_IsValid())
    {
      JumpToApplication();
    }

    /* Requirements 1 and 4: with no update started, launch the installed
       application on the User button or once the update window expires.
       Do not launch while an update is active: the vector table may already
       look valid even though the rest of the image is still incomplete. */
    if (!updateRequested && App_IsValid() &&
        (((HAL_GetTick() - bootStartTick) >= BOOT_WAIT_TIMEOUT_MS) ||
         buttonPressed))
    {
      JumpToApplication();
    }
  }
}

/**
  * @brief System Clock Configuration
  * @retval None
  */
void SystemClock_Config(void)
{
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

  /** Configure the main internal regulator output voltage
  */
  if (HAL_PWREx_ControlVoltageScaling(PWR_REGULATOR_VOLTAGE_SCALE1) != HAL_OK)
  {
    Error_Handler();
  }

  /** Configure LSE Drive Capability
  */
  HAL_PWR_EnableBkUpAccess();
  __HAL_RCC_LSEDRIVE_CONFIG(RCC_LSEDRIVE_LOW);

  /** Initializes the RCC Oscillators according to the specified parameters
  * in the RCC_OscInitTypeDef structure.
  */
  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_LSE|RCC_OSCILLATORTYPE_MSI;
  RCC_OscInitStruct.LSEState = RCC_LSE_ON;
  RCC_OscInitStruct.MSIState = RCC_MSI_ON;
  RCC_OscInitStruct.MSICalibrationValue = 0;
  RCC_OscInitStruct.MSIClockRange = RCC_MSIRANGE_9;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_MSI;
  RCC_OscInitStruct.PLL.PLLM = 5;
  RCC_OscInitStruct.PLL.PLLN = 71;
  RCC_OscInitStruct.PLL.PLLP = RCC_PLLP_DIV2;
  RCC_OscInitStruct.PLL.PLLQ = RCC_PLLQ_DIV2;
  RCC_OscInitStruct.PLL.PLLR = RCC_PLLR_DIV6;
  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
  {
    Error_Handler();
  }

  /** Initializes the CPU, AHB and APB buses clocks
  */
  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_SYSCLK
                              |RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
  RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV4;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV2;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_0) != HAL_OK)
  {
    Error_Handler();
  }

  /** Enable MSI Auto calibration
  */
  HAL_RCCEx_EnableMSIPLLMode();
}

/**
  * @brief LPUART1 Initialization Function
  * @param None
  * @retval None
  */
static void MX_LPUART1_UART_Init(void)
{

  /* USER CODE BEGIN LPUART1_Init 0 */

  /* USER CODE END LPUART1_Init 0 */

  /* USER CODE BEGIN LPUART1_Init 1 */

  /* USER CODE END LPUART1_Init 1 */
  hlpuart1.Instance = LPUART1;
  hlpuart1.Init.BaudRate = 209700;
  hlpuart1.Init.WordLength = UART_WORDLENGTH_7B;
  hlpuart1.Init.StopBits = UART_STOPBITS_1;
  hlpuart1.Init.Parity = UART_PARITY_NONE;
  hlpuart1.Init.Mode = UART_MODE_TX_RX;
  hlpuart1.Init.HwFlowCtl = UART_HWCONTROL_NONE;
  hlpuart1.Init.OneBitSampling = UART_ONE_BIT_SAMPLE_DISABLE;
  hlpuart1.AdvancedInit.AdvFeatureInit = UART_ADVFEATURE_NO_INIT;
  if (HAL_UART_Init(&hlpuart1) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN LPUART1_Init 2 */

  /* USER CODE END LPUART1_Init 2 */

}

/**
  * @brief GPIO Initialization Function
  * @param None
  * @retval None
  */
static void MX_GPIO_Init(void)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};
  /* USER CODE BEGIN MX_GPIO_Init_1 */

  /* USER CODE END MX_GPIO_Init_1 */

  /* GPIO Ports Clock Enable */
  __HAL_RCC_GPIOC_CLK_ENABLE();
  __HAL_RCC_GPIOH_CLK_ENABLE();
  __HAL_RCC_GPIOB_CLK_ENABLE();
  __HAL_RCC_GPIOG_CLK_ENABLE();
  HAL_PWREx_EnableVddIO2();
  __HAL_RCC_GPIOA_CLK_ENABLE();

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(GPIOB, LD3_Pin|LD2_Pin, GPIO_PIN_RESET);

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(GPIOG, USB_PowerSwitchOn_Pin|SMPS_V1_Pin|SMPS_EN_Pin|SMPS_SW_Pin, GPIO_PIN_RESET);

  /*Configure GPIO pin : B1_Pin */
  GPIO_InitStruct.Pin = B1_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_INPUT;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(B1_GPIO_Port, &GPIO_InitStruct);

  /*Configure GPIO pins : LD3_Pin LD2_Pin */
  GPIO_InitStruct.Pin = LD3_Pin|LD2_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);

  /*Configure GPIO pins : USB_OverCurrent_Pin SMPS_PG_Pin */
  GPIO_InitStruct.Pin = USB_OverCurrent_Pin|SMPS_PG_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_INPUT;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(GPIOG, &GPIO_InitStruct);

  /*Configure GPIO pins : USB_PowerSwitchOn_Pin SMPS_V1_Pin SMPS_EN_Pin SMPS_SW_Pin */
  GPIO_InitStruct.Pin = USB_PowerSwitchOn_Pin|SMPS_V1_Pin|SMPS_EN_Pin|SMPS_SW_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOG, &GPIO_InitStruct);

  /* USER CODE BEGIN MX_GPIO_Init_2 */

  /* USER CODE END MX_GPIO_Init_2 */
}

/* USER CODE BEGIN 4 */
/* An installed application is considered valid if its vector table holds an
   initial stack pointer inside SRAM1 and a reset handler inside the
   application's flash region. Erased flash (0xFFFFFFFF) fails both checks. */
static uint8_t App_IsValid(void)
{
  uint32_t appMsp   = *(volatile uint32_t *)APP_ADDRESS;
  uint32_t appReset = *(volatile uint32_t *)(APP_ADDRESS + 4U);

  if (appMsp <= SRAM1_START || appMsp > SRAM1_END || (appMsp & 0x7U) != 0U)
  {
    return 0;
  }

  if ((appReset & 1U) == 0U ||
      (appReset & ~1U) < APP_ADDRESS ||
      (appReset & ~1U) >= APP_FLASH_END)
  {
    return 0;
  }

  return 1;
}

/* Hand control to the application at APP_ADDRESS: shut down what the
   bootloader started, relocate the vector table, load the application's
   MSP and branch to its reset handler. Reusable for Requirements 2 and 4. */
#if defined(__arm__) || defined(__thumb__)
static void Bootloader_Branch(uint32_t appMsp, uint32_t appReset)
    __attribute__((naked, noreturn));

static void Bootloader_Branch(uint32_t appMsp, uint32_t appReset)
{
  __asm volatile(
      "msr msp, r0    \n"
      "bx r1          \n"
  );
}
#else
/* Host-test path used by Lab3_Tests/sim. */
static void Bootloader_Branch(uint32_t appMsp, uint32_t appReset)
    __attribute__((noreturn));

static void Bootloader_Branch(uint32_t appMsp, uint32_t appReset)
{
  __set_MSP(appMsp);
  ((void (*)(void))(uintptr_t)appReset)();
  for (;;) {}
}
#endif

static void JumpToApplication(void)
{
  uint32_t appMsp   = *(volatile uint32_t *)APP_ADDRESS;
  uint32_t appReset = *(volatile uint32_t *)(APP_ADDRESS + 4U);

  /* Detach from the host, then return clocks and peripherals to reset state. */
  USBD_DeInit(&hUsbDeviceFS);
  HAL_RCC_DeInit();
  HAL_DeInit();

  __disable_irq();

  /* Stop SysTick (HAL_RCC_DeInit restarts it) so it cannot fire into the app. */
  SysTick->CTRL = 0;
  SysTick->LOAD = 0;
  SysTick->VAL  = 0;
  SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk | SCB_ICSR_PENDSVCLR_Msk;

  /* Disable and clear every pending NVIC interrupt. */
  for (uint32_t i = 0; i < (sizeof(NVIC->ICER) / sizeof(NVIC->ICER[0])); i++)
  {
    NVIC->ICER[i] = 0xFFFFFFFFUL;
    NVIC->ICPR[i] = 0xFFFFFFFFUL;
  }

  /* Relocate the vector table. Keep PRIMASK set until the application's C
     runtime has initialized .data/.bss and main explicitly enables IRQs. */
  SCB->VTOR = APP_ADDRESS;
  __DSB();
  __ISB();
  Bootloader_Branch(appMsp, appReset);
}
/* USER CODE END 4 */

/**
  * @brief  This function is executed in case of error occurrence.
  * @retval None
  */
void Error_Handler(void)
{
  /* USER CODE BEGIN Error_Handler_Debug */
  /* User can add his own implementation to report the HAL error return state */
  __disable_irq();
  while (1)
  {
  }
  /* USER CODE END Error_Handler_Debug */
}
#ifdef USE_FULL_ASSERT
/**
  * @brief  Reports the name of the source file and the source line number
  *         where the assert_param error has occurred.
  * @param  file: pointer to the source file name
  * @param  line: assert_param error line source number
  * @retval None
  */
void assert_failed(uint8_t *file, uint32_t line)
{
  /* USER CODE BEGIN 6 */
  /* User can add his own implementation to report the file name and line number,
     ex: printf("Wrong parameters value: file %s on line %d\r\n", file, line) */
  /* USER CODE END 6 */
}
#endif /* USE_FULL_ASSERT */
