
import serial
import struct
import time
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

    if response != expected:
        raise RuntimeError(
            f"Expected {expected!r}, received {response!r}"
        )

def send_firmware():
    firmware = FIRMWARE_PATH.read_bytes()

    if not firmware:
        raise ValueError("Firmware file is empty")

    if len(firmware) > 960 * 1024:
        raise ValueError("Firmware exceeds application region")

    print(f"Firmware size: {len(firmware)} bytes")

    port = find_port()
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

        ser.write(struct.pack("<I", len(firmware)))
        ser.flush()

        wait_for_response(ser, "SIZE_OK")
        print("Firmware size accepted")

        for offset in range(0, len(firmware), CHUNK_SIZE):
            chunk = firmware[offset:offset + CHUNK_SIZE]

            ser.write(struct.pack("<H", len(chunk)))
            ser.write(chunk)
            ser.flush()

            sent = offset + len(chunk)

            if sent == len(firmware):
                wait_for_response(ser, "RECEIVED")
            else:
                wait_for_response(ser, "CHUNK_OK")

            print(f"Received: {sent}/{len(firmware)} bytes")

        print("Firmware transfer completed successfully")

if __name__ == "__main__":
    try:
        send_firmware()
    except (serial.SerialException, OSError,
            RuntimeError, ValueError) as error:
        print(f"Transfer failed: {error}")
