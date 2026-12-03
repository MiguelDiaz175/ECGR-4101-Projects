# ECGR 4101 Projects

Embedded systems projects for the STM32 NUCLEO-L496ZG-P.

| Project | Folder | Details |
|---------|--------|---------|
| Project 2 - Virtual Pet | [`project-2-virtual-pet/`](project-2-virtual-pet/) | [README](project-2-virtual-pet/README.md) |
| Project 3 - USB Bootloader | [`project-3-USB-bootloader/`](project-3-USB-bootloader/) | [README](project-3-USB-bootloader/README.md) |

## Project 3 - USB Bootloader

A USB CDC bootloader (`Lab3_Bootloader`, at `0x08000000`) receives a new
application image (`Lab3_Application`, at `0x08010000`) from a Python host
(`Lab3_Host/firmware_sender.py`), erases and reprograms the 480-page
application region, and jumps to the new application when the User button is
pressed.

- **Update-mode trigger:** after reset, the host has 10 s to send `UPDATE`;
  otherwise the installed application launches.
- **Firmware receive and flash write:** the host sends the image size, then
  acknowledged 256-byte chunks; the bootloader writes 8-byte double words,
  padding the tail with `0xFF`.
- **Button jump:** the User button relocates `SCB->VTOR`, loads the
  application's MSP, and branches to its reset handler.
- **Python host:** finds the bootloader's COM port and sends the `.bin` with
  start (`UPDATE` + size + CRC32) and per-chunk acknowledgement signaling.
- **Bonus B (CRC32):** the bootloader re-checks the written flash against the
  host's CRC32 and refuses to launch a mismatching image (red LED fast blink).

**Demo video:** <!-- TODO: paste the unlisted YouTube link here --> _YouTube link goes here_

See the [Project 3 README](project-3-USB-bootloader/README.md) for full
details, build steps, and demo steps.
