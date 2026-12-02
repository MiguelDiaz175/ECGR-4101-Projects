/* Host stand-ins for the HAL, CMSIS and USB device APIs that the bootloader's
   main.c and usbd_cdc_if.c use. Only what those two files touch is declared;
   behaviour lives in sim.c. */
#ifndef HAL_STUB_H
#define HAL_STUB_H

#include <stdint.h>
#include <stddef.h>
#include <string.h>

#define UNUSED(x) ((void)(x))
#define __IO volatile

typedef enum { HAL_OK = 0, HAL_ERROR, HAL_BUSY, HAL_TIMEOUT } HAL_StatusTypeDef;

/* ---- Cortex-M core ---- */
typedef struct { volatile uint32_t CTRL, LOAD, VAL; } SysTick_Type;
typedef struct { volatile uint32_t ICSR, VTOR; } SCB_Type;
typedef struct { volatile uint32_t ICER[8], ICPR[8]; } NVIC_Type;
extern SysTick_Type sim_systick;
extern SCB_Type sim_scb;
extern NVIC_Type sim_nvic;
#define SysTick (&sim_systick)
#define SCB     (&sim_scb)
#define NVIC    (&sim_nvic)
#define SCB_ICSR_PENDSTCLR_Msk (1UL << 25)
#define SCB_ICSR_PENDSVCLR_Msk (1UL << 27)
void __disable_irq(void);
void __enable_irq(void);
void __DSB(void);
void __ISB(void);
void __set_MSP(uint32_t topOfMainStack);

/* ---- HAL core / RCC / PWR ---- */
HAL_StatusTypeDef HAL_Init(void);
HAL_StatusTypeDef HAL_DeInit(void);
uint32_t HAL_GetTick(void);

typedef struct { uint32_t PLLState, PLLSource, PLLM, PLLN, PLLP, PLLQ, PLLR; } RCC_PLLInitTypeDef;
typedef struct
{
  uint32_t OscillatorType, HSEState, LSEState, HSIState, HSICalibrationValue;
  uint32_t LSIState, MSIState, MSICalibrationValue, MSIClockRange, HSI48State;
  RCC_PLLInitTypeDef PLL;
} RCC_OscInitTypeDef;
typedef struct { uint32_t ClockType, SYSCLKSource, AHBCLKDivider, APB1CLKDivider, APB2CLKDivider; } RCC_ClkInitTypeDef;

#define PWR_REGULATOR_VOLTAGE_SCALE1 0U
#define RCC_LSEDRIVE_LOW             0U
#define RCC_OSCILLATORTYPE_LSE       0x4U
#define RCC_OSCILLATORTYPE_MSI       0x10U
#define RCC_LSE_ON                   1U
#define RCC_MSI_ON                   1U
#define RCC_MSIRANGE_9               9U
#define RCC_PLL_ON                   2U
#define RCC_PLLSOURCE_MSI            1U
#define RCC_PLLP_DIV2                2U
#define RCC_PLLQ_DIV2                2U
#define RCC_PLLR_DIV6                6U
#define RCC_CLOCKTYPE_SYSCLK         1U
#define RCC_CLOCKTYPE_HCLK           2U
#define RCC_CLOCKTYPE_PCLK1          4U
#define RCC_CLOCKTYPE_PCLK2          8U
#define RCC_SYSCLKSOURCE_PLLCLK      3U
#define RCC_SYSCLK_DIV4              4U
#define RCC_HCLK_DIV1                1U
#define RCC_HCLK_DIV2                2U
#define FLASH_LATENCY_0              0U
#define __HAL_RCC_LSEDRIVE_CONFIG(x) ((void)(x))
#define __HAL_RCC_GPIOA_CLK_ENABLE() ((void)0)
#define __HAL_RCC_GPIOB_CLK_ENABLE() ((void)0)
#define __HAL_RCC_GPIOC_CLK_ENABLE() ((void)0)
#define __HAL_RCC_GPIOG_CLK_ENABLE() ((void)0)
#define __HAL_RCC_GPIOH_CLK_ENABLE() ((void)0)

HAL_StatusTypeDef HAL_PWREx_ControlVoltageScaling(uint32_t VoltageScaling);
void HAL_PWR_EnableBkUpAccess(void);
void HAL_PWREx_EnableVddIO2(void);
HAL_StatusTypeDef HAL_RCC_OscConfig(RCC_OscInitTypeDef *RCC_OscInitStruct);
HAL_StatusTypeDef HAL_RCC_ClockConfig(RCC_ClkInitTypeDef *RCC_ClkInitStruct, uint32_t FLatency);
void HAL_RCCEx_EnableMSIPLLMode(void);
HAL_StatusTypeDef HAL_RCC_DeInit(void);

/* ---- UART (LPUART1 init is compiled but unused) ---- */
typedef struct { int unused; } USART_TypeDef;
typedef struct
{
  uint32_t BaudRate, WordLength, StopBits, Parity, Mode, HwFlowCtl;
  uint32_t OverSampling, OneBitSampling, ClockPrescaler;
} UART_InitTypeDef;
typedef struct { uint32_t AdvFeatureInit; } UART_AdvFeatureInitTypeDef;
typedef struct { USART_TypeDef *Instance; UART_InitTypeDef Init; UART_AdvFeatureInitTypeDef AdvancedInit; } UART_HandleTypeDef;
extern USART_TypeDef sim_lpuart1;
#define LPUART1                      (&sim_lpuart1)
#define UART_WORDLENGTH_7B           0U
#define UART_STOPBITS_1              0U
#define UART_PARITY_NONE             0U
#define UART_MODE_TX_RX              0U
#define UART_HWCONTROL_NONE          0U
#define UART_ONE_BIT_SAMPLE_DISABLE  0U
#define UART_ADVFEATURE_NO_INIT      0U
HAL_StatusTypeDef HAL_UART_Init(UART_HandleTypeDef *huart);

/* ---- GPIO ---- */
typedef struct { int unused; } GPIO_TypeDef;
typedef struct { uint32_t Pin, Mode, Pull, Speed, Alternate; } GPIO_InitTypeDef;
typedef enum { GPIO_PIN_RESET = 0, GPIO_PIN_SET } GPIO_PinState;
extern GPIO_TypeDef sim_gpio[8];
#define GPIOA (&sim_gpio[0])
#define GPIOB (&sim_gpio[1])
#define GPIOC (&sim_gpio[2])
#define GPIOD (&sim_gpio[3])
#define GPIOE (&sim_gpio[4])
#define GPIOF (&sim_gpio[5])
#define GPIOG (&sim_gpio[6])
#define GPIOH (&sim_gpio[7])
#define GPIO_PIN_0  ((uint16_t)0x0001)
#define GPIO_PIN_3  ((uint16_t)0x0008)
#define GPIO_PIN_5  ((uint16_t)0x0020)
#define GPIO_PIN_6  ((uint16_t)0x0040)
#define GPIO_PIN_7  ((uint16_t)0x0080)
#define GPIO_PIN_8  ((uint16_t)0x0100)
#define GPIO_PIN_9  ((uint16_t)0x0200)
#define GPIO_PIN_10 ((uint16_t)0x0400)
#define GPIO_PIN_11 ((uint16_t)0x0800)
#define GPIO_PIN_12 ((uint16_t)0x1000)
#define GPIO_PIN_13 ((uint16_t)0x2000)
#define GPIO_PIN_14 ((uint16_t)0x4000)
#define GPIO_MODE_INPUT      0U
#define GPIO_MODE_OUTPUT_PP  1U
#define GPIO_MODE_IT_RISING  0x10110000U
#define GPIO_NOPULL          0U
#define GPIO_SPEED_FREQ_LOW  0U
void HAL_GPIO_Init(GPIO_TypeDef *GPIOx, GPIO_InitTypeDef *GPIO_Init);
void HAL_GPIO_WritePin(GPIO_TypeDef *GPIOx, uint16_t GPIO_Pin, GPIO_PinState PinState);
GPIO_PinState HAL_GPIO_ReadPin(GPIO_TypeDef *GPIOx, uint16_t GPIO_Pin);

/* ---- Flash ---- */
typedef struct { uint32_t TypeErase, Banks, Page, NbPages; } FLASH_EraseInitTypeDef;
#define FLASH_TYPEERASE_PAGES        0U
#define FLASH_BANK_1                 1U
#define FLASH_BANK_2                 2U
#define FLASH_TYPEPROGRAM_DOUBLEWORD 0U
#define FLASH_FLAG_ALL_ERRORS        0xC3FAU
extern uint32_t sim_flash_flags_cleared;
#define __HAL_FLASH_CLEAR_FLAG(f)    (sim_flash_flags_cleared |= (f))
HAL_StatusTypeDef HAL_FLASH_Unlock(void);
HAL_StatusTypeDef HAL_FLASH_Lock(void);
HAL_StatusTypeDef HAL_FLASHEx_Erase(FLASH_EraseInitTypeDef *pEraseInit, uint32_t *PageError);
HAL_StatusTypeDef HAL_FLASH_Program(uint32_t TypeProgram, uint32_t Address, uint64_t Data);

/* ---- USB device / CDC class ---- */
typedef enum { USBD_OK = 0U, USBD_BUSY, USBD_EMEM, USBD_FAIL } USBD_StatusTypeDef;
typedef struct { void *pClassData; } USBD_HandleTypeDef;
typedef struct { __IO uint32_t TxState; } USBD_CDC_HandleTypeDef;
typedef struct
{
  int8_t (*Init)(void);
  int8_t (*DeInit)(void);
  int8_t (*Control)(uint8_t cmd, uint8_t *pbuf, uint16_t length);
  int8_t (*Receive)(uint8_t *Buf, uint32_t *Len);
  int8_t (*TransmitCplt)(uint8_t *Buf, uint32_t *Len, uint8_t epnum);
} USBD_CDC_ItfTypeDef;
#define CDC_SEND_ENCAPSULATED_COMMAND 0x00U
#define CDC_GET_ENCAPSULATED_RESPONSE 0x01U
#define CDC_SET_COMM_FEATURE          0x02U
#define CDC_GET_COMM_FEATURE          0x03U
#define CDC_CLEAR_COMM_FEATURE        0x04U
#define CDC_SET_LINE_CODING           0x20U
#define CDC_GET_LINE_CODING           0x21U
#define CDC_SET_CONTROL_LINE_STATE    0x22U
#define CDC_SEND_BREAK                0x23U
uint8_t USBD_CDC_SetTxBuffer(USBD_HandleTypeDef *pdev, uint8_t *pbuff, uint32_t length);
uint8_t USBD_CDC_SetRxBuffer(USBD_HandleTypeDef *pdev, uint8_t *pbuff);
uint8_t USBD_CDC_ReceivePacket(USBD_HandleTypeDef *pdev);
uint8_t USBD_CDC_TransmitPacket(USBD_HandleTypeDef *pdev);
USBD_StatusTypeDef USBD_DeInit(USBD_HandleTypeDef *pdev);

#endif /* HAL_STUB_H */
