
import serial
import struct
import time
from pathlib import Path

PORT = "COM4"  # Change to the STM32 USB CDC COM port
BAUDRATE = 115200
CHUNK_SIZE = 256

FIRMWARE_PATH = (
    Path(__file__).resolve().parent.parent
    / "Lab3_Application"
    / "build"
    / "Debug"
    / "Lab3_Application.bin"
)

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

    with serial.Serial(
        PORT,
        BAUDRATE,
        timeout=5,
        write_timeout=5
    ) as ser:

        time.sleep(1)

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
        print("Note: Firmware was not written to flash.")

if __name__ == "__main__":
    try:
        send_firmware()
    except (serial.SerialException, OSError,
            RuntimeError, ValueError) as error:
        print(f"Transfer failed: {error}")
