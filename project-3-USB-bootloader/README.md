# Project 3 - USB Bootloader

USB CDC bootloader for the STM32 NUCLEO-L496ZG-P. The bootloader receives an
application image from a Python host over the board's USB OTG FS port, erases
and programs the application flash region, and hands control to the new
application when the User button is pressed.

**Demo video:** <!-- TODO: paste the unlisted YouTube link here --> _YouTube link goes here_

## Project layout

- `Lab3_Bootloader/` - bootloader, linked at `0x08000000` (64 KB)
- `Lab3_Application/` - minimal LED-blink application, linked at `0x08010000` (960 KB)
- `Lab3_Host/firmware_sender.py` - Python USB CDC update tool
- `Lab3_Tests/` - host-side simulation tests for every requirement
- `project-3-stm/` - original blank Project 3 scaffold retained for reference

## How it works

### Flash layout

| Region      | Address range               | Size   | Pages (2 KB)                          |
|-------------|-----------------------------|--------|---------------------------------------|
| Bootloader  | `0x08000000` - `0x0800FFFF` | 64 KB  | 0-31 (bank 1)                         |
| Application | `0x08010000` - `0x080FFFFF` | 960 KB | 32-255 (bank 1) + 0-255 (bank 2) = 480 |

Each project's `STM32L496xx_FLASH.ld` encodes its half of this split.

### Requirement 1 - USB port and update-mode trigger

`MX_USB_DEVICE_Init()` starts the CubeMX USB device stack, so the board
enumerates as a CDC virtual COM port (VID/PID `0483:5740`). After reset the
bootloader opens a **10 second update window**:

- If the host sends the 6-byte command `UPDATE` inside the window, the
  bootloader replies `UPDATE_OK` and stays in update mode.
- If nothing arrives and a valid application is installed, the bootloader
  launches it when the window expires.
- With no valid application installed (erased or garbage vector table), the
  bootloader waits indefinitely.

USB packets arrive in `CDC_Receive_FS()` (`USB_DEVICE/App/usbd_cdc_if.c`),
which only copies them into a 4 KB ring buffer. The main loop drains the ring
through `Bootloader_Task()`, so flash work never runs inside the USB interrupt.

The **end of the transfer is found from a length prefix**: right after
`UPDATE`, the host sends the image size as a little-endian `uint32`, followed
by the image's CRC32 (see Bonus B). The bootloader rejects a size of 0 or
anything larger than 960 KB, and knows it is done when exactly that many bytes
have been programmed. A 15 second inactivity
timeout aborts a stalled transfer (reply `ERROR`) so a new one can start.

### Requirement 2 - Erasing and programming the application region

1. On receiving the size, the bootloader unlocks the flash controller and
   erases **exactly the 480 application pages** (bank 1 pages 32-255, then
   bank 2 pages 0-255), one page per main-loop pass so USB keeps being
   serviced. It never touches pages 0-31, where the bootloader lives. It then
   replies `SIZE_OK`.
2. The host sends the image as chunks: a `uint16` length followed by up to 256
   data bytes. Every chunk except the last must be a multiple of 8 bytes, so
   every chunk starts on a double-word boundary.
3. Each chunk is collected in a RAM buffer and written with
   `HAL_FLASH_Program(FLASH_TYPEPROGRAM_DOUBLEWORD, ...)`, 8 bytes at a time.
   If the final chunk is not a multiple of 8, it is padded with `0xFF` (the
   erased-flash value), so every byte of the image lands in flash unchanged.
4. The bootloader replies `CHUNK_OK` after each chunk. After the last one it
   verifies the CRC32 (Bonus B), locks the flash controller again, and replies
   `RECEIVED`. Any erase or program error locks flash, replies `ERROR`, and
   turns on the red LED.

### Requirement 4 / hand-off - Jumping to the application

`JumpToApplication()` in `Lab3_Bootloader/Core/Src/main.c` mirrors the
Cortex-M reset sequence for the application:

1. De-initializes USB, clocks and HAL peripherals, stops SysTick, and disables
   and clears every NVIC interrupt, so nothing from the bootloader fires into
   the application.
2. Sets `SCB->VTOR = 0x08010000`, so interrupts use the application's vector
   table.
3. Loads the MSP from the application's first vector-table word
   (`*(uint32_t *)0x08010000`).
4. Branches to the application's reset handler
   (`*(uint32_t *)0x08010004`).

Before jumping, `App_IsValid()` checks that the initial MSP points into SRAM1
and the reset handler points into the application region, so the bootloader
never jumps into erased or garbage flash.

The **User button (B1, PC13)** triggers the jump:

- While waiting in the update window (no update started), pressing it
  launches the installed application immediately, with no transfer needed.
- After a new image has been written, the bootloader stays put with the blue
  LED blinking until the button is pressed, then launches the new firmware.
  Set `LAUNCH_AFTER_UPDATE` to `1` in the bootloader's `main.c` to launch
  automatically instead.
- While a transfer is in progress, the button is ignored, because the flash
  holds a half-written image.

### Requirement 3 - Python host

`Lab3_Host/firmware_sender.py`:

1. Reads the `.bin` file in binary mode and checks its size (1 byte to 960 KB).
2. Finds the bootloader's COM port by USB VID/PID (or uses `--port`).
3. Sends `UPDATE`, waits for `UPDATE_OK`; sends the `uint32` size and the
   `uint32` CRC32 (`zlib.crc32` of the file), then waits up to 60 s for
   `SIZE_OK` (the full 480-page erase takes ~10 s).
4. Sends the image in 256-byte chunks and **waits for each chunk's
   acknowledgement before sending the next**, so the bootloader's receive
   buffer can never overflow while it is programming flash.
5. Stops with an error message if the bootloader answers `ERROR`,
   `CRC_ERROR`, or anything unexpected.

### Bonus B - CRC32 verification

A transfer can be silently corrupted (a dropped byte, noise, or a buffering
bug), and without a check the bootloader would jump into a broken image.

- The Python script computes the standard CRC-32 (`zlib.crc32`, IEEE
  polynomial, reflected, init/final XOR `0xFFFFFFFF`) over the `.bin` file and
  sends it right after the size.
- After the last double word is programmed, the bootloader recomputes the
  CRC-32 in software (16-entry nibble table, `Crc32()` in `usbd_cdc_if.c`)
  over the bytes **read back from flash** at `0x08010000`, so it checks what
  was actually written, not just what arrived over USB. The `0xFF` padding
  after the image is not included.
- **Match:** reply `RECEIVED`; the blue LED blinks and the User button
  launches the image.
- **Mismatch:** the bootloader erases the application's first page, which
  holds the vector table. `App_IsValid()` then rejects the image, so neither
  the User button nor the 10 s boot timeout can launch it, even after a reset.
  It locks flash, replies `CRC_ERROR`, and **fast-blinks the red LED** until
  the host starts a new update. Running the script again recovers.

**Demo the failure case:** `python firmware_sender.py --bad-crc` sends a
deliberately wrong CRC32. The whole image is transferred and written, then the
bootloader replies `CRC_ERROR`, the red LED fast-blinks, and the User button
does nothing. Run `python firmware_sender.py` again (no flag) to install a good
image.

Limitation: the CRC is only checked right after an update. It is not stored
in flash and re-checked on every boot, so later flash corruption (rare) would
not be detected.

### Status LEDs (bootloader)

| LED          | Meaning                                                    |
|--------------|------------------------------------------------------------|
| Blue LD2 on  | Bootloader running, waiting for an update or the button   |
| Blue LD2 blinking | New firmware written; press the User button to launch |
| Red LD3 on   | Last transfer failed (cleared by the next `UPDATE`)        |
| Red LD3 fast blink | Written image failed its CRC32 check; it will not be launched |

The application blinks green LD1: 500 ms toggle with `FAST_BLINK 0`, 100 ms
with `FAST_BLINK 1`.

## Hardware connections

Use both board connectors during an update:

- **USB PWR** connects the onboard ST-Link for power, flashing, and debugging.
- **USER USB** connects the STM32 USB CDC bootloader to the host computer.

The ST-Link virtual COM port (`0483:374B`) is not the bootloader port.

## Build

Configure and build both STM32 projects with the Debug preset:

```powershell
cd Lab3_Bootloader
cmake --preset Debug
cmake --build --preset Debug

cd ..\Lab3_Application
cmake --preset Debug
cmake --build --preset Debug
```

The important outputs are:

- `Lab3_Bootloader/build/Debug/Lab3_Bootloader.elf`
- `Lab3_Application/build/Debug/Lab3_Application.bin`

## Initial flash

Connect USB PWR and flash `Lab3_Bootloader.elf` with the STM32Cube ST-Link
debugger. For the "before" state, either flash the slow-blink
`Lab3_Application.elf` once with ST-Link (it is linked at `0x08010000`), or
send it through the bootloader as below. After this, application updates go
through USER USB only.

## Send an application update (demo steps)

Install the host dependency once:

```powershell
python -m pip install pyserial
```

1. Set `FAST_BLINK` to `1` in `Lab3_Application/Core/Src/main.c` and rebuild
   the application.
2. Connect both USB cables, then run:

   ```powershell
   cd Lab3_Host
   python firmware_sender.py
   ```

   Optional arguments: `--bin <path to .bin>` and `--port <COM port>`.
3. Press the board's black RESET button when the tool says it is waiting for
   the bootloader COM port (the update must start within the 10 s window).
4. Wait for `Firmware transfer completed successfully`. The blue LED blinks.
5. Press the blue User button. The application starts and LD1 blinks fast.

Repeat with a different build to update again. No ST-Link is needed.

## Tests

Run the requirement suite from this directory:

```powershell
python Lab3_Tests/test_requirements.py -v
```

The tests require PySerial and a host GCC compiler (MSYS2 ucrt64 on Windows).
They compile the real bootloader sources against a simulated HAL and exercise
USB packet splitting, full application-region erase and programming, invalid
inputs, timeouts, interrupted transfers, the button-triggered hand-off,
repeated updates, and the CRC32 check (bootloader CRC matches Python's
`zlib.crc32`; a mismatching image is rejected and can never be launched). Build both firmware projects first to enable the build-output
checks.
