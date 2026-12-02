/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : usbd_cdc_if.c
  * @version        : v2.0_Cube
  * @brief          : Usb device for Virtual Com Port.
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
#include "usbd_cdc_if.h"

/* USER CODE BEGIN INCLUDE */
#include <string.h>
/* USER CODE END INCLUDE */

/* Private typedef -----------------------------------------------------------*/
/* Private define ------------------------------------------------------------*/
/* Private macro -------------------------------------------------------------*/

/* USER CODE BEGIN PV */


#define APPLICATION_FLASH_SIZE (960UL * 1024UL)
#define FIRMWARE_CHUNK_SIZE 256U
#define USB_RING_SIZE 4096U
#define TRANSFER_TIMEOUT_MS 15000U

typedef enum
{
    RX_COMMAND,
    RX_SIZE,
    RX_CRC,
    RX_ERASE,
    RX_CHUNK_LENGTH,
    RX_CHUNK_DATA,
    RX_DONE,
    RX_ERROR
} BootRxState;

typedef enum
{
    REPLY_NONE,
    REPLY_UPDATE_OK,
    REPLY_SIZE_OK,
    REPLY_CHUNK_OK,
    REPLY_RECEIVED,
    REPLY_CRC_ERROR,
    REPLY_ERROR
} BootReply;

/* USB callback writes head; main loop writes tail. */
static uint8_t usbRing[USB_RING_SIZE];
static volatile uint32_t usbHead = 0;
static volatile uint32_t usbTail = 0;
static volatile uint8_t usbOverflow = 0;

static BootRxState rxState = RX_COMMAND;
static BootReply pendingReply = REPLY_NONE;

static uint8_t commandBuffer[6];
static uint8_t commandIndex = 0;

static uint8_t sizeBuffer[4];
static uint8_t sizeIndex = 0;

/* Bonus B: CRC32 of the image, sent by the host right after the size. */
static uint8_t crcBuffer[4];
static uint8_t crcIndex = 0;
static uint32_t expectedCrc = 0;
static uint8_t crcFailed = 0;   /* survives the receiver reset; cleared by UPDATE */

static uint8_t lengthBuffer[2];
static uint8_t lengthIndex = 0;

static uint8_t firmwareChunk[FIRMWARE_CHUNK_SIZE];
static uint16_t chunkLength = 0;
static uint16_t chunkIndex = 0;

static uint32_t expectedFirmwareSize = 0;
static uint32_t firmwareBytesProcessed = 0;
static uint32_t lastActivityTime = 0;
static uint32_t eraseBank = FLASH_BANK_1;
static uint32_t erasePage = 32U;

static uint8_t updateStarted = 0;
static volatile uint8_t replyInFlight = 0;

/* Persistent USB transmit buffer */
static uint8_t replyBuffer[16];



/* Private variables ---------------------------------------------------------*/

/* USER CODE END PV */

/** @addtogroup STM32_USB_OTG_DEVICE_LIBRARY
  * @brief Usb device library.
  * @{
  */

/** @addtogroup USBD_CDC_IF
  * @{
  */

/** @defgroup USBD_CDC_IF_Private_TypesDefinitions USBD_CDC_IF_Private_TypesDefinitions
  * @brief Private types.
  * @{
  */

/* USER CODE BEGIN PRIVATE_TYPES */

/* USER CODE END PRIVATE_TYPES */

/**
  * @}
  */

/** @defgroup USBD_CDC_IF_Private_Defines USBD_CDC_IF_Private_Defines
  * @brief Private defines.
  * @{
  */

/* USER CODE BEGIN PRIVATE_DEFINES */


/* USER CODE END PRIVATE_DEFINES */

/**
  * @}
  */

/** @defgroup USBD_CDC_IF_Private_Macros USBD_CDC_IF_Private_Macros
  * @brief Private macros.
  * @{
  */

/* USER CODE BEGIN PRIVATE_MACRO */

/* USER CODE END PRIVATE_MACRO */

/**
  * @}
  */

/** @defgroup USBD_CDC_IF_Private_Variables USBD_CDC_IF_Private_Variables
  * @brief Private variables.
  * @{
  */
/* Create buffer for reception and transmission           */
/* It's up to user to redefine and/or remove those define */
/** Received data over USB are stored in this buffer      */
uint8_t UserRxBufferFS[APP_RX_DATA_SIZE];

/** Data to send over USB CDC are stored in this buffer   */
uint8_t UserTxBufferFS[APP_TX_DATA_SIZE];

/* USER CODE BEGIN PRIVATE_VARIABLES */


/* USER CODE END PRIVATE_VARIABLES */

/**
  * @}
  */

/** @defgroup USBD_CDC_IF_Exported_Variables USBD_CDC_IF_Exported_Variables
  * @brief Public variables.
  * @{
  */

extern USBD_HandleTypeDef hUsbDeviceFS;

/* USER CODE BEGIN EXPORTED_VARIABLES */

/* USER CODE END EXPORTED_VARIABLES */

/**
  * @}
  */

/** @defgroup USBD_CDC_IF_Private_FunctionPrototypes USBD_CDC_IF_Private_FunctionPrototypes
  * @brief Private functions declaration.
  * @{
  */

static int8_t CDC_Init_FS(void);
static int8_t CDC_DeInit_FS(void);
static int8_t CDC_Control_FS(uint8_t cmd, uint8_t* pbuf, uint16_t length);
static int8_t CDC_Receive_FS(uint8_t* pbuf, uint32_t *Len);
static int8_t CDC_TransmitCplt_FS(uint8_t *pbuf, uint32_t *Len, uint8_t epnum);

/* USER CODE BEGIN PRIVATE_FUNCTIONS_DECLARATION */


static uint8_t USBRing_Pop(uint8_t *data);
static void Bootloader_ResetReceiver(void);
static void Bootloader_Fail(void);
static void Bootloader_ProcessByte(uint8_t data);
static uint32_t Crc32(const uint8_t *data, uint32_t length);
static uint8_t Bootloader_VerifyImage(void);



/* USER CODE END PRIVATE_FUNCTIONS_DECLARATION */

/**
  * @}
  */

USBD_CDC_ItfTypeDef USBD_Interface_fops_FS =
{
  CDC_Init_FS,
  CDC_DeInit_FS,
  CDC_Control_FS,
  CDC_Receive_FS,
  CDC_TransmitCplt_FS
};

/* Private functions ---------------------------------------------------------*/
/**
  * @brief  Initializes the CDC media low layer over the FS USB IP
  * @retval USBD_OK if all operations are OK else USBD_FAIL
  */
static int8_t CDC_Init_FS(void)
{
  /* USER CODE BEGIN 3 */
  /* Set Application Buffers */
  USBD_CDC_SetTxBuffer(&hUsbDeviceFS, UserTxBufferFS, 0);
  USBD_CDC_SetRxBuffer(&hUsbDeviceFS, UserRxBufferFS);
  return (USBD_OK);
  /* USER CODE END 3 */
}

/**
  * @brief  DeInitializes the CDC media low layer
  * @retval USBD_OK if all operations are OK else USBD_FAIL
  */
static int8_t CDC_DeInit_FS(void)
{
  /* USER CODE BEGIN 4 */
  return (USBD_OK);
  /* USER CODE END 4 */
}

/**
  * @brief  Manage the CDC class requests
  * @param  cmd: Command code
  * @param  pbuf: Buffer containing command data (request parameters)
  * @param  length: Number of data to be sent (in bytes)
  * @retval Result of the operation: USBD_OK if all operations are OK else USBD_FAIL
  */
static int8_t CDC_Control_FS(uint8_t cmd, uint8_t* pbuf, uint16_t length)
{
  /* USER CODE BEGIN 5 */
  switch(cmd)
  {
    case CDC_SEND_ENCAPSULATED_COMMAND:

    break;

    case CDC_GET_ENCAPSULATED_RESPONSE:

    break;

    case CDC_SET_COMM_FEATURE:

    break;

    case CDC_GET_COMM_FEATURE:

    break;

    case CDC_CLEAR_COMM_FEATURE:

    break;

  /*******************************************************************************/
  /* Line Coding Structure                                                       */
  /*-----------------------------------------------------------------------------*/
  /* Offset | Field       | Size | Value  | Description                          */
  /* 0      | dwDTERate   |   4  | Number |Data terminal rate, in bits per second*/
  /* 4      | bCharFormat |   1  | Number | Stop bits                            */
  /*                                        0 - 1 Stop bit                       */
  /*                                        1 - 1.5 Stop bits                    */
  /*                                        2 - 2 Stop bits                      */
  /* 5      | bParityType |  1   | Number | Parity                               */
  /*                                        0 - None                             */
  /*                                        1 - Odd                              */
  /*                                        2 - Even                             */
  /*                                        3 - Mark                             */
  /*                                        4 - Space                            */
  /* 6      | bDataBits  |   1   | Number Data bits (5, 6, 7, 8 or 16).          */
  /*******************************************************************************/
    case CDC_SET_LINE_CODING:

    break;

    case CDC_GET_LINE_CODING:

    break;

    case CDC_SET_CONTROL_LINE_STATE:

    break;

    case CDC_SEND_BREAK:

    break;

  default:
    break;
  }

  return (USBD_OK);
  /* USER CODE END 5 */
}

/**
  * @brief  Data received over USB OUT endpoint are sent over CDC interface
  *         through this function.
  *
  *         @note
  *         This function will issue a NAK packet on any OUT packet received on
  *         USB endpoint until exiting this function. If you exit this function
  *         before transfer is complete on CDC interface (ie. using DMA controller)
  *         it will result in receiving more data while previous ones are still
  *         not sent.
  *
  * @param  Buf: Buffer of data to be received
  * @param  Len: Number of data received (in bytes)
  * @retval Result of the operation: USBD_OK if all operations are OK else USBD_FAIL
  */
static int8_t CDC_Receive_FS(uint8_t* Buf, uint32_t *Len)
{

/* USER CODE BEGIN 6 */

/* Copy the complete USB packet into the ring buffer. */
for (uint32_t i = 0; i < *Len; i++)
{
    uint32_t nextHead =
        (usbHead + 1U) % USB_RING_SIZE;

    if (nextHead == usbTail)
    {
        usbOverflow = 1;
        break;
    }

    usbRing[usbHead] = Buf[i];
    usbHead = nextHead;
}

/* Always rearm the endpoint after copying the packet. */
USBD_CDC_SetRxBuffer(&hUsbDeviceFS, UserRxBufferFS);
USBD_CDC_ReceivePacket(&hUsbDeviceFS);

return USBD_OK;

/* USER CODE END 6 */

   
}

/**
  * @brief  CDC_Transmit_FS
  *         Data to send over USB IN endpoint are sent over CDC interface
  *         through this function.
  *         @note
  *
  *
  * @param  Buf: Buffer of data to be sent
  * @param  Len: Number of data to be sent (in bytes)
  * @retval USBD_OK if all operations are OK else USBD_FAIL or USBD_BUSY
  */
uint8_t CDC_Transmit_FS(uint8_t* Buf, uint16_t Len)
{
  uint8_t result = USBD_OK;
  /* USER CODE BEGIN 7 */
  USBD_CDC_HandleTypeDef *hcdc = (USBD_CDC_HandleTypeDef*)hUsbDeviceFS.pClassData;
  if (hcdc == NULL || hcdc->TxState != 0){   /* NULL while USB is unplugged */
    return USBD_BUSY;
  }
  USBD_CDC_SetTxBuffer(&hUsbDeviceFS, Buf, Len);
  result = USBD_CDC_TransmitPacket(&hUsbDeviceFS);
  /* USER CODE END 7 */
  return result;
}

/**
  * @brief  CDC_TransmitCplt_FS
  *         Data transmitted callback
  *
  *         @note
  *         This function is IN transfer complete callback used to inform user that
  *         the submitted Data is successfully sent over USB.
  *
  * @param  Buf: Buffer of data to be received
  * @param  Len: Number of data received (in bytes)
  * @retval Result of the operation: USBD_OK if all operations are OK else USBD_FAIL
  */
static int8_t CDC_TransmitCplt_FS(uint8_t *Buf, uint32_t *Len, uint8_t epnum)
{
  uint8_t result = USBD_OK;
  /* USER CODE BEGIN 13 */
  UNUSED(Buf);
UNUSED(Len);
UNUSED(epnum);

/* The USB driver has finished using replyBuffer. */
replyInFlight = 0;


return USBD_OK;

  /* USER CODE END 13 */
  return result;
}

/* USER CODE BEGIN PRIVATE_FUNCTIONS_IMPLEMENTATION */


static uint8_t USBRing_Pop(uint8_t *data)
{
    if (usbTail == usbHead)
    {
        return 0;
    }

    *data = usbRing[usbTail];
    usbTail = (usbTail + 1U) % USB_RING_SIZE;

    return 1;
}

static void Bootloader_ResetReceiver(void)
{
    rxState = RX_COMMAND;
    pendingReply = REPLY_NONE;
    replyInFlight = 0;

    commandIndex = 0;
    sizeIndex = 0;
    crcIndex = 0;
    expectedCrc = 0;
    lengthIndex = 0;
    chunkLength = 0;
    chunkIndex = 0;

    expectedFirmwareSize = 0;
    firmwareBytesProcessed = 0;
    eraseBank = FLASH_BANK_1;
    erasePage = 32U;

    updateStarted = 0;
    lastActivityTime = HAL_GetTick();
}

static void Bootloader_Fail(void)
{
    /* Red LD3 on: the last transfer failed (cleared by the next UPDATE). */
    HAL_GPIO_WritePin(LD3_GPIO_Port, LD3_Pin, GPIO_PIN_SET);
    HAL_FLASH_Lock();
    rxState = RX_ERROR;
    pendingReply = REPLY_ERROR;
}

static void Bootloader_ProcessByte(uint8_t data)
{
    switch (rxState)
    {
        case RX_COMMAND:
        {
            commandBuffer[commandIndex++] = data;

            if (commandIndex == 6)
            {
                commandIndex = 0;

                if (memcmp(commandBuffer, "UPDATE", 6) == 0)
                {
                    updateStarted = 1;
                    crcFailed = 0;
                    lastActivityTime = HAL_GetTick();
                    HAL_GPIO_WritePin(LD3_GPIO_Port, LD3_Pin, GPIO_PIN_RESET);

                    pendingReply = REPLY_UPDATE_OK;
                    rxState = RX_SIZE;
                }
                else
                {
                    Bootloader_Fail();
                }
            }
            break;
        }

        case RX_SIZE:
        {
            sizeBuffer[sizeIndex++] = data;

            if (sizeIndex == 4)
            {
                sizeIndex = 0;

                expectedFirmwareSize =
                    ((uint32_t)sizeBuffer[0]) |
                    ((uint32_t)sizeBuffer[1] << 8) |
                    ((uint32_t)sizeBuffer[2] << 16) |
                    ((uint32_t)sizeBuffer[3] << 24);

                if (expectedFirmwareSize == 0 ||
                    expectedFirmwareSize >
                        APPLICATION_FLASH_SIZE)
                {
                    Bootloader_Fail();
                    break;
                }

                rxState = RX_CRC;
            }
            break;
        }

        case RX_CRC:
        {
            crcBuffer[crcIndex++] = data;

            if (crcIndex == 4)
            {
                crcIndex = 0;

                expectedCrc =
                    ((uint32_t)crcBuffer[0]) |
                    ((uint32_t)crcBuffer[1] << 8) |
                    ((uint32_t)crcBuffer[2] << 16) |
                    ((uint32_t)crcBuffer[3] << 24);

                /* Erase the complete application region before programming.
                   Bootloader_Task erases one page per call so USB continues to
                   be serviced instead of disappearing during one long erase. */
                HAL_FLASH_Unlock();
                __HAL_FLASH_CLEAR_FLAG(FLASH_FLAG_ALL_ERRORS);
                eraseBank = FLASH_BANK_1;
                erasePage = 32U;
                rxState = RX_ERASE;
            }
            break;
        }

        case RX_ERASE:
        {
            /* Erasing is driven by Bootloader_Task, not by received bytes. */
            break;
        }

        case RX_CHUNK_LENGTH:
        {
            lengthBuffer[lengthIndex++] = data;

            if (lengthIndex == 2)
            {
                lengthIndex = 0;

                chunkLength =
                    (uint16_t)lengthBuffer[0] |
                    ((uint16_t)lengthBuffer[1] << 8);

                uint32_t remaining =
                    expectedFirmwareSize -
                    firmwareBytesProcessed;

                /* Only the final chunk may be a non-multiple of 8,
                   keeping every flash write double-word aligned. */
                if (chunkLength == 0 ||
                    chunkLength > FIRMWARE_CHUNK_SIZE ||
                    chunkLength > remaining ||
                    ((chunkLength & 7U) && chunkLength != remaining))
                {
                    Bootloader_Fail();
                }
                else
                {
                    chunkIndex = 0;
                    rxState = RX_CHUNK_DATA;
                }
            }
            break;
        }

        case RX_CHUNK_DATA:
        {
            firmwareChunk[chunkIndex++] = data;

            if (chunkIndex == chunkLength)
            {
                /* Pad a final partial double word with erased-flash bytes. */
                while (chunkIndex & 7U)
                {
                    firmwareChunk[chunkIndex++] = 0xFF;
                }

                for (uint16_t i = 0; i < chunkIndex; i += 8U)
                {
                    uint64_t dword;
                    memcpy(&dword, &firmwareChunk[i], 8U);

                    if (HAL_FLASH_Program(FLASH_TYPEPROGRAM_DOUBLEWORD,
                            APP_ADDRESS + firmwareBytesProcessed + i,
                            dword) != HAL_OK)
                    {
                        Bootloader_Fail();
                        return;
                    }
                }

                firmwareBytesProcessed += chunkLength;

                if (firmwareBytesProcessed ==
                    expectedFirmwareSize)
                {
                    /* Bonus B: only accept the image if what is now in flash
                       matches the CRC the host computed over the .bin. */
                    if (Bootloader_VerifyImage())
                    {
                        HAL_FLASH_Lock();
                        pendingReply = REPLY_RECEIVED;
                        rxState = RX_DONE;
                    }
                    else
                    {
                        crcFailed = 1;
                        Bootloader_Fail();
                        pendingReply = REPLY_CRC_ERROR;
                    }
                }
                else
                {
                    pendingReply = REPLY_CHUNK_OK;
                    rxState = RX_CHUNK_LENGTH;
                }
            }
            break;
        }

        case RX_DONE:
        case RX_ERROR:
        default:
        {
            /* Do not process further firmware bytes. */
            break;
        }
    }
}

/* Standard CRC-32 (IEEE 802.3, reflected, poly 0xEDB88320, init and final
   XOR 0xFFFFFFFF) - the same value Python's zlib.crc32() returns. A 16-entry
   nibble table keeps it small (64 bytes) while staying fast enough to check
   a full 960 KB region in about a second. */
static uint32_t Crc32(const uint8_t *data, uint32_t length)
{
    static const uint32_t table[16] = {
        0x00000000UL, 0x1DB71064UL, 0x3B6E20C8UL, 0x26D930ACUL,
        0x76DC4190UL, 0x6B6B51F4UL, 0x4DB26158UL, 0x5005713CUL,
        0xEDB88320UL, 0xF00F9344UL, 0xD6D6A3E8UL, 0xCB61B38CUL,
        0x9B64C2B0UL, 0x86D3D2D4UL, 0xA00AE278UL, 0xBDBDF21CUL
    };
    uint32_t crc = 0xFFFFFFFFUL;

    for (uint32_t i = 0; i < length; i++)
    {
        crc ^= data[i];
        crc = (crc >> 4) ^ table[crc & 0x0FU];
        crc = (crc >> 4) ^ table[crc & 0x0FU];
    }

    return crc ^ 0xFFFFFFFFUL;
}

/* Recompute the CRC over the bytes just programmed (read back from flash,
   not from the RAM buffer). On a mismatch, erase the application's first
   page so its vector table is blank: App_IsValid() then rejects the image,
   so neither the User button nor the boot timeout can ever launch it, even
   after a reset. Flash is still unlocked when this is called. */
static uint8_t Bootloader_VerifyImage(void)
{
    uint32_t actualCrc =
        Crc32((const uint8_t *)(uintptr_t)APP_ADDRESS, expectedFirmwareSize);

    if (actualCrc == expectedCrc)
    {
        return 1;
    }

    FLASH_EraseInitTypeDef erase = {
        FLASH_TYPEERASE_PAGES,
        FLASH_BANK_1,
        32U,              /* first application page (0x08010000) */
        1U
    };
    uint32_t pageError;
    (void)HAL_FLASHEx_Erase(&erase, &pageError);

    return 0;
}

/* Returns 1 while the last transfer is known to have failed its CRC check. */
uint8_t Bootloader_CrcFailed(void)
{
    return crcFailed;
}

/* Returns 1 once the host has sent "UPDATE" and a transfer is in progress.
   main() uses this to cancel the auto-launch window (Requirement 1). */
uint8_t Bootloader_UpdateStarted(void)
{
    return updateStarted;
}

/* Returns 1 once an image is fully written and RECEIVED has been sent. */
uint8_t Bootloader_Task(void)
{
    uint8_t data;

    /* Detect ring-buffer overflow. */
    if (usbOverflow)
    {
        Bootloader_Fail();
    }

    /* Check timeout only while awaiting transfer data. */
    if (updateStarted &&
        pendingReply == REPLY_NONE &&
        !replyInFlight &&
        rxState != RX_ERASE &&
        rxState != RX_DONE &&
        rxState != RX_ERROR)
    {
        if ((HAL_GetTick() - lastActivityTime) >=
            TRANSFER_TIMEOUT_MS)
        {
            Bootloader_Fail();
        }
    }

    /* Wait for any previous USB reply to finish. */
    if (replyInFlight)
    {
        return 0;
    }

    /* Send a pending reply before consuming more data. */
    if (pendingReply != REPLY_NONE)
    {
        const char *message = NULL;

        switch (pendingReply)
        {
            case REPLY_UPDATE_OK:
                message = "UPDATE_OK\n";
                break;

            case REPLY_SIZE_OK:
                message = "SIZE_OK\n";
                break;

            case REPLY_CHUNK_OK:
                message = "CHUNK_OK\n";
                break;

            case REPLY_RECEIVED:
                message = "RECEIVED\n";
                break;

            case REPLY_CRC_ERROR:
                message = "CRC_ERROR\n";
                break;

            case REPLY_ERROR:
                message = "ERROR\n";
                break;

            default:
                break;
        }

        
        if (message != NULL)
        {
            uint16_t length = (uint16_t)strlen(message);

            memcpy(replyBuffer, message, length);

            /* Mark transmission active before starting USB transfer. */
            replyInFlight = 1;

            uint8_t result = CDC_Transmit_FS(replyBuffer, length);

            if (result == USBD_OK)
            {
                pendingReply = REPLY_NONE;
                lastActivityTime = HAL_GetTick();
            }
            else
            {
                /* Transmission did not start. Retry later. */
                replyInFlight = 0;
            }
        }


        return 0;
    }

    /* Do not consume more bytes after completion/error. */
    
    if (rxState == RX_DONE || rxState == RX_ERROR)
    {
        uint8_t done = (rxState == RX_DONE);

        /* Discard leftover bytes from the old transfer. */
        usbTail = usbHead;
        usbOverflow = 0;

        Bootloader_ResetReceiver();
        return done;
    }

    /* Erase one 2 KB page per task call.  This preserves the requirement to
       clear the entire application region while giving USB interrupts and the
       main loop a chance to run between page operations. */
    if (rxState == RX_ERASE)
    {
        FLASH_EraseInitTypeDef erase = {
            FLASH_TYPEERASE_PAGES,
            eraseBank,
            erasePage,
            1U
        };
        uint32_t pageError;

        if (HAL_FLASHEx_Erase(&erase, &pageError) != HAL_OK)
        {
            Bootloader_Fail();
            return 0;
        }

        erasePage++;

        if (eraseBank == FLASH_BANK_1 && erasePage == 256U)
        {
            eraseBank = FLASH_BANK_2;
            erasePage = 0U;
        }
        else if (eraseBank == FLASH_BANK_2 && erasePage == 256U)
        {
            pendingReply = REPLY_SIZE_OK;
            rxState = RX_CHUNK_LENGTH;
            lastActivityTime = HAL_GetTick();
        }

        return 0;
    }


    /* Consume buffered USB data in the main loop. */
    while (USBRing_Pop(&data))
    {
        lastActivityTime = HAL_GetTick();
        Bootloader_ProcessByte(data);

        /* Stop at protocol boundaries to send a reply. */
        if (pendingReply != REPLY_NONE)
        {
            break;
        }
    }
    return 0;
}






/* USER CODE END PRIVATE_FUNCTIONS_IMPLEMENTATION */

/**
  * @}
  */

/**
  * @}
  */
