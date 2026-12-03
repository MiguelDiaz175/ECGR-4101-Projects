"""Send a Lab3_Application .bin to the Lab 3 USB CDC bootloader.

Usage:
    python firmware_sender.py                      # default build/Debug .bin, auto-detect port
    python firmware_sender.py --bin path/to/app.bin --port COM5
    python firmware_sender.py --bad-crc            # demo: send a wrong CRC32 on purpose

Protocol (all integers little-endian):
    host -> "UPDATE"              board -> "UPDATE_OK"
    host -> u32 size + u32 CRC32  board -> "SIZE_OK"   (after erasing the app region)
    host -> u16 len + <=256 bytes board -> "CHUNK_OK"  (or "RECEIVED" for the last one)
Any failure is answered with "ERROR". If the image read back from flash does
not match the CRC32 (Bonus B), the last chunk is answered with "CRC_ERROR"
and the bootloader refuses to launch it.
"""

import argparse
import serial
import struct
import time
import zlib
from pathlib import Path
from serial.tools import list_ports

BOOTLOADER_VID_PID = (0x0483, 0x5740)  # Lab3_Bootloader usbd_desc.c
BAUDRATE = 115200
CHUNK_SIZE = 256

FIRMWARE_PATH = (
    Path(__file__).resolve().parent.parent
    / "Lab3_Application"
    / "build"
    / "Debug"
    / "Lab3_Application.bin"
)

def find_port(timeout=30):
    print("Waiting for bootloader COM port (press Reset on the board)...")
    deadline = time.time() + timeout
    while time.time() < deadline:
        for port in list_ports.comports():
            if (port.vid, port.pid) == BOOTLOADER_VID_PID:
                return port.device
        time.sleep(0.2)
    raise RuntimeError("Bootloader COM port not found")

def wait_for_response(ser, expected):
    response = ser.readline().decode(
        "ascii", errors="replace"
    ).strip()

    if response == "CRC_ERROR":
        raise RuntimeError(
            "CRC32 mismatch: the image in flash does not match the .bin file. "
            "The bootloader will not launch it; run the script again"
        )

    if response != expected:
        raise RuntimeError(
            f"Expected {expected!r}, received {response!r}"
        )

def send_firmware(firmware_path=None, port=None, bad_crc=False):
    firmware_path = Path(firmware_path) if firmware_path else FIRMWARE_PATH
    print(f"Firmware file: {firmware_path}")
    firmware = firmware_path.read_bytes()

    if not firmware:
        raise ValueError("Firmware file is empty")

    if len(firmware) > 960 * 1024:
        raise ValueError("Firmware exceeds application region")

    crc = zlib.crc32(firmware) & 0xFFFFFFFF
    print(f"Firmware size: {len(firmware)} bytes, CRC32: 0x{crc:08X}")

    if bad_crc:
        # Demo of Bonus B: announce a CRC that cannot match the image, so the
        # bootloader must detect the mismatch and refuse to launch it.
        crc ^= 0xFFFFFFFF
        print(f"BAD-CRC DEMO: sending wrong CRC32 0x{crc:08X} on purpose")

    port = port or find_port()
    print(f"Using {port}")

    with serial.Serial(
        port,
        BAUDRATE,
        timeout=60,  # allow worst-case full app-region erase before SIZE_OK
        write_timeout=5
    ) as ser:

        time.sleep(1)
        ser.reset_input_buffer()  # drop any reply left from an interrupted run

        print("Requesting update mode...")
        ser.write(b"UPDATE")
        ser.flush()

        wait_for_response(ser, "UPDATE_OK")
        print("Bootloader entered update mode")

        ser.write(struct.pack("<II", len(firmware), crc))
        ser.flush()

        wait_for_response(ser, "SIZE_OK")
        print("Firmware size and CRC32 accepted")

        for offset in range(0, len(firmware), CHUNK_SIZE):
            chunk = firmware[offset:offset + CHUNK_SIZE]

            ser.write(struct.pack("<H", len(chunk)))
            ser.write(chunk)
            ser.flush()

            sent = offset + len(chunk)

            if sent == len(firmware) and bad_crc:
                response = ser.readline().decode("ascii", errors="replace").strip()
                print(f"Received: {sent}/{len(firmware)} bytes")
                if response != "CRC_ERROR":
                    raise RuntimeError(
                        f"Bad-CRC demo: expected 'CRC_ERROR', received {response!r}")
                print("BAD-CRC DEMO: bootloader detected the CRC32 mismatch and "
                      "rejected the image (red LED blinks fast, User button does nothing)")
                print("Run the script again without --bad-crc to install a good image")
                return
            elif sent == len(firmware):
                wait_for_response(ser, "RECEIVED")
            else:
                wait_for_response(ser, "CHUNK_OK")

            print(f"Received: {sent}/{len(firmware)} bytes")

        print("Firmware transfer completed successfully (CRC32 verified by the bootloader)")
        print("Press the blue User button on the board to launch the new application")

def parse_args():
    parser = argparse.ArgumentParser(
        description="Send an application .bin to the Lab 3 USB bootloader")
    parser.add_argument(
        "--bin", dest="firmware_path", type=Path, default=None,
        help=f"application image to send (default: {FIRMWARE_PATH})")
    parser.add_argument(
        "--port", default=None,
        help="bootloader COM port, e.g. COM5 or /dev/ttyACM0 "
             "(default: auto-detect by USB VID/PID 0483:5740)")
    parser.add_argument(
        "--bad-crc", action="store_true",
        help="demo of Bonus B: send a deliberately wrong CRC32 so the "
             "bootloader rejects the image")
    return parser.parse_args()

if __name__ == "__main__":
    args = parse_args()
    try:
        send_firmware(args.firmware_path, args.port, args.bad_crc)
    except (serial.SerialException, OSError,
            RuntimeError, ValueError) as error:
        print(f"Transfer failed: {error}")
