# Project 3 - USB Bootloader

Blank STM32 project for the NUCLEO-L496ZG-P used in Project 2.

The STM32 project is in `project-3-stm/`. It keeps the Project 2 toolchain,
startup code, linker script, CubeMX configuration, CMSIS/HAL/BSP drivers, and
USB host support files. Project 2 application code was intentionally omitted.

## Build

From `project-3-stm/`:

```powershell
cmake --preset Debug
cmake --build --preset Debug
```

Application code starts in `Core/Src/main.c`. The main loop is empty.
