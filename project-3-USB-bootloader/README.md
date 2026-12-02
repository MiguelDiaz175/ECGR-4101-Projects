# Project 3 - USB Bootloader

USB CDC bootloader for the STM32 NUCLEO-L496ZG-P. The bootloader receives an
application image from a Python host, erases and programs the application flash
region, and transfers control to the new application.

## Project layout

- `Lab3_Bootloader/` - bootloader linked at `0x08000000`
- `Lab3_Application/` - sample LED application linked at `0x08010000`
- `Lab3_Host/firmware_sender.py` - Python USB CDC update tool
- `Lab3_Tests/` - host-side requirement and recovery tests
- `project-3-stm/` - original blank Project 3 scaffold retained for reference

## Hardware connections

Use both board connectors during an update:

- **USB PWR** connects the onboard ST-Link for power, flashing, and debugging.
- **USER USB** connects the STM32 USB CDC bootloader to the host computer.

The bootloader USB device uses VID/PID `0483:5740`. The ST-Link virtual COM
port (`0483:374B`) is not the bootloader port.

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

## Initial bootloader flash

Connect USB PWR and flash `Lab3_Bootloader.elf` with the STM32Cube ST-Link
debugger. Only the bootloader must be flashed through ST-Link; later application
updates are sent through USER USB.

## Send an application update

Install the host dependency once:

```powershell
python -m pip install pyserial
```

Connect both USB cables, then run:

```powershell
cd Lab3_Host
python firmware_sender.py
```

Press the board's RESET button when the tool asks for the bootloader COM port.
The tool automatically selects the CDC port with VID/PID `0483:5740`, sends the
application size, waits for the complete application-region erase, and transfers
the binary in acknowledged 256-byte chunks.

After `Firmware transfer completed successfully`, the bootloader launches the
new application. The sample application toggles LD1 every 500 ms.

On later resets, the bootloader waits 10 seconds for an update before launching
the installed application. The user button can launch a valid installed
application during that waiting window.

## Tests

Run the requirement suite from this directory:

```powershell
python Lab3_Tests/test_requirements.py -v
```

The tests require PySerial and a host GCC compiler. They exercise USB packet
splitting, full application-region erase and programming, invalid inputs,
timeouts, interrupted transfers, application handoff, and repeated updates.
