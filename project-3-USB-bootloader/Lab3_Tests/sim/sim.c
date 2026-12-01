/* Host simulation of the Lab 3 bootloader.

   The real Lab3_Bootloader Core/Src/main.c and USB_DEVICE/App/usbd_cdc_if.c
   are compiled into this file unchanged (against hal_stub.h). Around them it
   models the hardware they talk to:
     - 1 MB of flash mapped at its real address 0x08000000, enforcing the
       STM32L4 rules (unlock first, 2 KB page erase ~25 ms, aligned 8-byte
       programming onto erased memory only);
     - the USB CDC endpoints (host->device packets, device->host replies);
     - SysTick time, the User button and the jump into the application.
   test_requirements.py drives it through ctypes. */

#include "hal_stub.h"
#include <stdarg.h>
#include <stdio.h>

/* ---- The code under test ---- */
#include "usbd_cdc_if.c"

static uint8_t sim_hooked_task(void);
#define main bootloader_main
#define Bootloader_Task sim_hooked_task   /* lets each main-loop pass advance simulated time */
#include "main.c"
#undef Bootloader_Task
#undef main

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif

#define SIM_FLASH_BASE      0x08000000UL
#define SIM_FLASH_END       0x08100000UL
#define SIM_PAGE_BYTES      0x800UL
#define SIM_PAGES_PER_BANK  256U
#define SIM_PAGE_ERASE_MS   25U            /* RM0351 tERASE max ~24.5 ms */
#define SIM_FLASH(addr)     ((uint8_t *)(uintptr_t)(addr))

enum { SIM_RETURNED = 1, SIM_JUMPED, SIM_STAYED };

/* ---- Simulated hardware ---- */
SysTick_Type sim_systick;
SCB_Type sim_scb;
NVIC_Type sim_nvic;
USART_TypeDef sim_lpuart1;
GPIO_TypeDef sim_gpio[8];
USBD_HandleTypeDef hUsbDeviceFS;
static USBD_CDC_HandleTypeDef sim_hcdc;

uint32_t sim_tick;
char sim_error[256];                       /* first misuse of flash/USB seen */

int sim_flash_locked;
uint32_t sim_flash_flags_cleared;
uint16_t sim_page_erases[2 * SIM_PAGES_PER_BANK];
uint32_t sim_programs;
int32_t sim_fail_program_at;               /* -1 = never */
int sim_fail_erase;
static int sim_flash_mapped;

static uint8_t *sim_tx_src;
static uint32_t sim_tx_src_len;
char sim_tx_log[8192];
static uint32_t sim_tx_log_len;

/* ---- main() scenario inputs ---- */
uint32_t sim_max_ms, sim_button_ms, sim_inject_ms, sim_host_gone_ms, sim_unplug_ms;
uint8_t sim_inject_buf[256];
uint32_t sim_inject_len;
int sim_auto_host;

/* ---- main() observations ---- */
int sim_usb_init_calls, sim_usb_deinit_calls, sim_rcc_deinit_calls, sim_hal_deinit_calls;
uint32_t sim_jump_tick, sim_jump_msp, sim_jump_vtor, sim_jump_systick_ctrl, sim_entered;
int sim_jump_irq_enabled, sim_jump_nvic_cleared, sim_jump_usb_stopped, sim_jump_flash_locked;
static int sim_irq_enabled, sim_msp_loaded, sim_trap_installed, sim_outcome;
static uint32_t sim_trap_addr;
static void *sim_jmp[5];

static void sim_fail(const char *fmt, ...)
{
  if (sim_error[0] != '\0')
  {
    return;
  }
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(sim_error, sizeof sim_error, fmt, ap);
  va_end(ap);
}

/* ---- Flash ---- */
HAL_StatusTypeDef HAL_FLASH_Unlock(void) { sim_flash_locked = 0; return HAL_OK; }
HAL_StatusTypeDef HAL_FLASH_Lock(void)   { sim_flash_locked = 1; return HAL_OK; }

HAL_StatusTypeDef HAL_FLASHEx_Erase(FLASH_EraseInitTypeDef *e, uint32_t *pageError)
{
  *pageError = 0xFFFFFFFFU;
  if (sim_flash_locked)
  {
    sim_fail("erase while flash locked");
  }
  else if (e->TypeErase != FLASH_TYPEERASE_PAGES ||
           (e->Banks != FLASH_BANK_1 && e->Banks != FLASH_BANK_2) ||
           e->NbPages == 0U || e->Page + e->NbPages > SIM_PAGES_PER_BANK)
  {
    sim_fail("invalid erase: type %u bank %u page %u count %u",
             (unsigned)e->TypeErase, (unsigned)e->Banks, (unsigned)e->Page, (unsigned)e->NbPages);
  }
  else
  {
    for (uint32_t p = e->Page; p < e->Page + e->NbPages; p++)
    {
      uint32_t index = (e->Banks == FLASH_BANK_2 ? SIM_PAGES_PER_BANK : 0U) + p;
      sim_page_erases[index]++;
      memset(SIM_FLASH(SIM_FLASH_BASE + index * SIM_PAGE_BYTES), 0xFF, SIM_PAGE_BYTES);
      sim_tick += SIM_PAGE_ERASE_MS;
    }
  }
  return sim_fail_erase ? HAL_ERROR : HAL_OK;
}

HAL_StatusTypeDef HAL_FLASH_Program(uint32_t type, uint32_t addr, uint64_t data)
{
  if (sim_flash_locked)
  {
    sim_fail("program while flash locked at 0x%08X", (unsigned)addr);
  }
  else if (type != FLASH_TYPEPROGRAM_DOUBLEWORD || (addr & 7U) != 0U)
  {
    sim_fail("program not an aligned double word at 0x%08X", (unsigned)addr);
  }
  else if (addr < APP_ADDRESS || addr + 8U > SIM_FLASH_END)
  {
    sim_fail("program outside the application region at 0x%08X", (unsigned)addr);
  }
  else
  {
    for (uint32_t i = 0; i < 8U; i++)
    {
      if (SIM_FLASH(addr)[i] != 0xFFU)
      {
        sim_fail("program onto non-erased flash at 0x%08X", (unsigned)addr);
        break;
      }
    }
    memcpy(SIM_FLASH(addr), &data, 8U);
  }
  if (sim_fail_program_at >= 0 && sim_programs == (uint32_t)sim_fail_program_at)
  {
    sim_programs++;
    return HAL_ERROR;
  }
  sim_programs++;
  return HAL_OK;
}

/* ---- USB CDC ---- */
uint8_t USBD_CDC_SetTxBuffer(USBD_HandleTypeDef *pdev, uint8_t *pbuff, uint32_t length)
{
  UNUSED(pdev);
  sim_tx_src = pbuff;
  sim_tx_src_len = length;
  return USBD_OK;
}

uint8_t USBD_CDC_SetRxBuffer(USBD_HandleTypeDef *pdev, uint8_t *pbuff) { UNUSED(pdev); UNUSED(pbuff); return USBD_OK; }
uint8_t USBD_CDC_ReceivePacket(USBD_HandleTypeDef *pdev) { UNUSED(pdev); return USBD_OK; }

uint8_t USBD_CDC_TransmitPacket(USBD_HandleTypeDef *pdev)
{
  USBD_CDC_HandleTypeDef *hcdc = (USBD_CDC_HandleTypeDef *)pdev->pClassData;
  if (hcdc == NULL)
  {
    return USBD_FAIL;
  }
  if (hcdc->TxState != 0U)
  {
    return USBD_BUSY;
  }
  if (sim_tx_src_len > 64U)
  {
    sim_fail("reply longer than one USB packet");
  }
  hcdc->TxState = 1U;   /* the host reads it later, straight from the device's buffer */
  return USBD_OK;
}

USBD_StatusTypeDef USBD_DeInit(USBD_HandleTypeDef *pdev)
{
  sim_usb_deinit_calls++;
  if (pdev->pClassData != NULL)
  {
    USBD_Interface_fops_FS.DeInit();
  }
  pdev->pClassData = NULL;
  return USBD_OK;
}

void sim_usb_connect(void)
{
  sim_hcdc.TxState = 0U;
  hUsbDeviceFS.pClassData = &sim_hcdc;
  USBD_Interface_fops_FS.Init();
}

void sim_usb_unplug(void)
{
  USBD_Interface_fops_FS.DeInit();
  hUsbDeviceFS.pClassData = NULL;       /* as USBD_CDC_DeInit() does */
}

void MX_USB_DEVICE_Init(void)
{
  sim_usb_init_calls++;
  if (hUsbDeviceFS.pClassData == NULL)
  {
    sim_usb_connect();
  }
}

/* Host -> device: deliver data as USB OUT packets of at most `packet` bytes. */
void sim_rx_packets(const uint8_t *data, uint32_t len, uint32_t packet)
{
  if (packet == 0U || packet > 64U)
  {
    packet = 64U;
  }
  while (len > 0U && hUsbDeviceFS.pClassData != NULL)
  {
    uint8_t buf[64];
    uint32_t n = len < packet ? len : packet;
    uint32_t received = n;
    memcpy(buf, data, n);
    USBD_Interface_fops_FS.Receive(buf, &received);
    data += n;
    len -= n;
  }
}

void sim_rx(const uint8_t *data, uint32_t len) { sim_rx_packets(data, len, 64U); }

/* Device -> host: the host reads the pending reply (if any); returns its length. */
int sim_tx_take(char *out, int max)
{
  if (hUsbDeviceFS.pClassData == NULL || sim_hcdc.TxState == 0U)
  {
    return 0;
  }
  uint32_t n = sim_tx_src_len < (uint32_t)max ? sim_tx_src_len : (uint32_t)max;
  memcpy(out, sim_tx_src, n);
  if (sim_tx_log_len + n < sizeof sim_tx_log)
  {
    memcpy(sim_tx_log + sim_tx_log_len, out, n);
    sim_tx_log_len += n;
    sim_tx_log[sim_tx_log_len] = '\0';
  }
  sim_hcdc.TxState = 0U;
  uint32_t len = n;
  USBD_Interface_fops_FS.TransmitCplt(sim_tx_src, &len, 0x81U);
  return (int)n;
}

/* ---- Rest of HAL / CMSIS ---- */
uint32_t HAL_GetTick(void) { return sim_tick; }
HAL_StatusTypeDef HAL_Init(void) { return HAL_OK; }
HAL_StatusTypeDef HAL_PWREx_ControlVoltageScaling(uint32_t v) { UNUSED(v); return HAL_OK; }
void HAL_PWR_EnableBkUpAccess(void) {}
void HAL_PWREx_EnableVddIO2(void) {}
HAL_StatusTypeDef HAL_RCC_OscConfig(RCC_OscInitTypeDef *p) { UNUSED(p); return HAL_OK; }
HAL_StatusTypeDef HAL_RCC_ClockConfig(RCC_ClkInitTypeDef *p, uint32_t l) { UNUSED(p); UNUSED(l); return HAL_OK; }
void HAL_RCCEx_EnableMSIPLLMode(void) {}
HAL_StatusTypeDef HAL_UART_Init(UART_HandleTypeDef *h) { UNUSED(h); return HAL_OK; }
void HAL_GPIO_Init(GPIO_TypeDef *p, GPIO_InitTypeDef *i) { UNUSED(p); UNUSED(i); }
void HAL_GPIO_WritePin(GPIO_TypeDef *p, uint16_t pin, GPIO_PinState s) { UNUSED(p); UNUSED(pin); UNUSED(s); }

GPIO_PinState HAL_GPIO_ReadPin(GPIO_TypeDef *port, uint16_t pin)
{
  return (port == B1_GPIO_Port && pin == B1_Pin && sim_tick >= sim_button_ms) ? GPIO_PIN_SET : GPIO_PIN_RESET;
}

/* Like the real HAL: HAL_RCC_DeInit() finishes with HAL_InitTick(), restarting SysTick. */
HAL_StatusTypeDef HAL_RCC_DeInit(void)
{
  sim_rcc_deinit_calls++;
  SysTick->LOAD = 3999U;
  SysTick->VAL = 0U;
  SysTick->CTRL = 7U;
  return HAL_OK;
}

/* Like the real HAL on STM32L4: resets all bus peripherals, including the
   flash interface, which comes out of reset locked. */
HAL_StatusTypeDef HAL_DeInit(void)
{
  sim_hal_deinit_calls++;
  sim_flash_locked = 1;
  return HAL_OK;
}

void __disable_irq(void) { sim_irq_enabled = 0; }
void __DSB(void) {}
void __ISB(void) {}

void __set_MSP(uint32_t msp)
{
  sim_msp_loaded = 1;
  sim_jump_tick = sim_tick;
  sim_jump_msp = msp;
  sim_jump_vtor = SCB->VTOR;
  sim_jump_irq_enabled = sim_irq_enabled;
  sim_jump_systick_ctrl = SysTick->CTRL;
  sim_jump_usb_stopped = (sim_usb_deinit_calls > 0 && hUsbDeviceFS.pClassData == NULL);
  sim_jump_flash_locked = sim_flash_locked;
  sim_jump_nvic_cleared = 1;
  for (int i = 0; i < 8; i++)
  {
    if (NVIC->ICER[i] != 0xFFFFFFFFU || NVIC->ICPR[i] != 0xFFFFFFFFU)
    {
      sim_jump_nvic_cleared = 0;
    }
  }
}

void __enable_irq(void)
{
  sim_irq_enabled = 1;
  if (sim_msp_loaded && !sim_trap_installed)
  {
    sim_outcome = SIM_JUMPED;            /* can't follow the branch on this host */
    __builtin_longjmp(sim_jmp, 1);
  }
}

/* ---- Jump observation ---- */
#if defined(__x86_64__)
static void sim_app_entered(void)
{
  sim_entered = sim_trap_addr;
  sim_outcome = SIM_JUMPED;
  __builtin_longjmp(sim_jmp, 1);
}
#endif

/* Plant "movabs rax, sim_app_entered; jmp rax" at the application's reset
   handler address so the bootloader's real branch can be observed.
   Returns 0 if planted, -1 if the vector is out of range or the host isn't x86-64. */
int sim_install_entry_trap(void)
{
#if defined(__x86_64__)
  uint32_t entry = *(volatile uint32_t *)(uintptr_t)(APP_ADDRESS + 4U);
  if (entry < APP_ADDRESS || entry > SIM_FLASH_END - 12U)
  {
    return -1;
  }
  uint8_t *p = SIM_FLASH(entry);
  uint64_t target = (uint64_t)(uintptr_t)&sim_app_entered;
  p[0] = 0x48;
  p[1] = 0xB8;
  memcpy(p + 2, &target, 8U);
  p[10] = 0xFF;
  p[11] = 0xE0;
#ifdef _WIN32
  FlushInstructionCache(GetCurrentProcess(), p, 12);
#endif
  sim_trap_addr = entry;
  sim_trap_installed = 1;
  return 0;
#else
  return -1;
#endif
}

/* One pass of the bootloader's main loop: advance 1 ms and play the scenario. */
static uint8_t sim_hooked_task(void)
{
  char discard[64];
  sim_tick++;
  if (sim_tick == sim_inject_ms)
  {
    sim_rx(sim_inject_buf, sim_inject_len);
  }
  if (sim_tick == sim_unplug_ms)
  {
    sim_usb_unplug();
  }
  if (sim_auto_host && sim_tick < sim_host_gone_ms)
  {
    (void)sim_tx_take(discard, sizeof discard);
  }
  if (sim_tick >= sim_max_ms)
  {
    sim_outcome = SIM_STAYED;
    __builtin_longjmp(sim_jmp, 1);
  }
  return Bootloader_Task();
}

/* Run the real bootloader main() until it jumps or sim_max_ms passes. */
int sim_run_main(void)
{
  sim_outcome = 0;
  sim_msp_loaded = 0;
  if (__builtin_setjmp(sim_jmp) == 0)
  {
    bootloader_main();
    sim_outcome = SIM_RETURNED;
  }
  return sim_outcome;
}

/* ---- Test API ---- */
int sim_init(void)
{
  if (!sim_flash_mapped)
  {
    void *want = (void *)(uintptr_t)SIM_FLASH_BASE;
    size_t size = SIM_FLASH_END - SIM_FLASH_BASE;
#ifdef _WIN32
    void *got = VirtualAlloc(want, size, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
#else
    void *got = mmap(want, size, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
#endif
    sim_flash_mapped = (got == want);
  }
  return sim_flash_mapped ? 0 : -1;
}

static uint8_t sim_boot_pattern(uint32_t i) { return (uint8_t)(i * 31U + 7U); }

int sim_bootloader_region_intact(void)
{
  for (uint32_t i = 0; i < APP_ADDRESS - SIM_FLASH_BASE; i++)
  {
    if (SIM_FLASH(SIM_FLASH_BASE)[i] != sim_boot_pattern(i))
    {
      return 0;
    }
  }
  return 1;
}

/* Reset button: everything restarts except flash contents. */
void sim_reboot(void)
{
  sim_tick = 0;
  sim_error[0] = '\0';
  sim_flash_locked = 1;
  sim_flash_flags_cleared = 0;
  memset(sim_page_erases, 0, sizeof sim_page_erases);
  sim_programs = 0;
  sim_fail_program_at = -1;
  sim_fail_erase = 0;
  sim_tx_src = NULL;
  sim_tx_src_len = 0;
  sim_tx_log[0] = '\0';
  sim_tx_log_len = 0;
  memset(&sim_systick, 0, sizeof sim_systick);
  memset(&sim_scb, 0, sizeof sim_scb);
  memset(&sim_nvic, 0, sizeof sim_nvic);

  sim_max_ms = 60000U;
  sim_button_ms = sim_inject_ms = sim_host_gone_ms = sim_unplug_ms = UINT32_MAX;
  sim_inject_len = 0;
  sim_auto_host = 1;

  sim_usb_init_calls = sim_usb_deinit_calls = sim_rcc_deinit_calls = sim_hal_deinit_calls = 0;
  sim_jump_tick = sim_jump_msp = sim_jump_vtor = sim_jump_systick_ctrl = sim_entered = 0;
  sim_jump_irq_enabled = sim_jump_nvic_cleared = sim_jump_usb_stopped = sim_jump_flash_locked = 0;
  sim_irq_enabled = 1;
  sim_msp_loaded = sim_trap_installed = 0;
  sim_trap_addr = 0;

  /* Bootloader RAM state as after reset. */
  usbHead = usbTail = 0;
  usbOverflow = 0;
  Bootloader_ResetReceiver();

  hUsbDeviceFS.pClassData = NULL;
  sim_usb_connect();
}

/* Fresh board: bootloader pattern below 0x08010000, an old (non-erased,
   invalid) application above it. */
void sim_reset(void)
{
  for (uint32_t i = 0; i < APP_ADDRESS - SIM_FLASH_BASE; i++)
  {
    SIM_FLASH(SIM_FLASH_BASE)[i] = sim_boot_pattern(i);
  }
  memset(SIM_FLASH(APP_ADDRESS), 0xA5, SIM_FLASH_END - APP_ADDRESS);
  sim_reboot();
}

uint8_t sim_task(void) { return Bootloader_Task(); }
uint8_t sim_step(uint32_t ms) { sim_tick += ms; return Bootloader_Task(); }
int sim_overflowed(void) { return usbOverflow; }
int sim_app_valid(void) { return App_IsValid(); }
