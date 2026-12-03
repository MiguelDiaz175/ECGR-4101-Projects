"""Requirement tests for the Lab 3 USB bootloader, application and Python host.

How it works
  * The real Lab3_Bootloader main.c and usbd_cdc_if.c are compiled for this PC
    (sim/sim.c + sim/hal_stub.h) with flash, USB CDC, SysTick and the User
    button simulated. Flash is mapped at its real address, 0x08000000.
  * The real Lab3_Host/firmware_sender.py is run against that simulation.
  * The built ELF/.bin outputs are checked (those tests skip if not built).

Run:     python Lab3_Tests/test_requirements.py -v
Needs:   a host gcc (on Windows: MSYS2 ucrt64 or mingw64) and pyserial.
Remove:  delete the Lab3_Tests folder; nothing else references it.
"""

import contextlib
import ctypes
import io
import os
import random
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import types
import unittest
import zlib
from pathlib import Path
from unittest import mock

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
BOOT = ROOT / "Lab3_Bootloader"
APP = ROOT / "Lab3_Application"
HOST = ROOT / "Lab3_Host"
BUILD = HERE / "build"

FLASH_BASE, FLASH_END = 0x08000000, 0x08100000
APP_BASE = 0x08010000
APP_MAX = FLASH_END - APP_BASE                 # 960 KB
PAGE = 0x800
SRAM1_START, SRAM1_END = 0x20000000, 0x20040000
WINDOW_MS = 10_000                             # Requirement 1 auto-launch window
NEVER = 0xFFFFFFFF
JUMPED, STAYED = 2, 3
APP_MSP, APP_RESET = SRAM1_END, APP_BASE + 0x101   # synthetic vector table

lib = None
fs = None          # Lab3_Host/firmware_sender module
trap_ok = False    # can the jump target itself be observed on this host?


# --------------------------------------------------------------------------
# Building and talking to the simulation
# --------------------------------------------------------------------------
def find_gcc():
    found = shutil.which("gcc")
    if found:
        return found
    for path in ("C:/msys64/ucrt64/bin/gcc.exe", "C:/msys64/mingw64/bin/gcc.exe"):
        if Path(path).exists():
            return path
    return None


def build_sim():
    gcc = find_gcc()
    if gcc is None:
        raise unittest.SkipTest("no host gcc found (on Windows install MSYS2 ucrt64 gcc)")
    stubs = BUILD / "stubs"
    stubs.mkdir(parents=True, exist_ok=True)
    for name in ("stm32l4xx.h", "stm32l4xx_hal.h"):
        (stubs / name).write_text('#include "hal_stub.h"\n')
    for name in ("usbd_def.h", "usbd_core.h", "usbd_cdc.h"):     # real usbd_conf.h pulls in main.h
        (stubs / name).write_text('#include "hal_stub.h"\n#include "main.h"\n')
    out = BUILD / ("bootsim.dll" if os.name == "nt" else "bootsim.so")
    includes = [stubs, HERE / "sim", BOOT / "Core/Inc", BOOT / "Core/Src", BOOT / "USB_DEVICE/App"]
    cmd = [gcc, "-std=gnu11", "-O0", "-g", "-shared", "-Wall",
           "-Wno-int-to-pointer-cast", "-Wno-unused-function", "-Wno-main",
           *(f"-I{d}" for d in includes), "-o", str(out), str(HERE / "sim/sim.c")]
    cmd.append("-static-libgcc" if os.name == "nt" else "-fPIC")
    env = dict(os.environ, PATH=str(Path(gcc).parent) + os.pathsep + os.environ.get("PATH", ""))
    result = subprocess.run(cmd, capture_output=True, text=True, env=env)
    if result.returncode != 0:
        raise RuntimeError("simulation build failed:\n" + result.stderr)
    return out


def setUpModule():
    global lib, fs
    if lib is not None:                          # already built and loaded in this process
        return
    lib = ctypes.CDLL(str(build_sim()))
    lib.sim_task.restype = ctypes.c_uint8
    lib.sim_step.restype = ctypes.c_uint8
    lib.sim_step.argtypes = [ctypes.c_uint32]
    lib.sim_rx.argtypes = [ctypes.c_char_p, ctypes.c_uint32]
    lib.sim_rx_packets.argtypes = [ctypes.c_char_p, ctypes.c_uint32, ctypes.c_uint32]
    lib.sim_tx_take.argtypes = [ctypes.c_char_p, ctypes.c_int]
    if lib.sim_init() != 0:
        raise unittest.SkipTest("could not map simulated flash at 0x08000000")
    sys.path.insert(0, str(HOST))
    try:
        import firmware_sender
        fs = firmware_sender
    except ImportError:
        fs = None                                # Req 3 tests skip


def var(name, ctype=ctypes.c_uint32):
    return ctype.in_dll(lib, name)


def get(name, ctype=ctypes.c_uint32):
    return var(name, ctype).value


def put(name, value, ctype=ctypes.c_uint32):
    var(name, ctype).value = value


def flash(addr, size):
    return ctypes.string_at(addr, size)


def write_flash(addr, data):
    ctypes.memmove(addr, data, len(data))


def erases():
    return list(var("sim_page_erases", ctypes.c_uint16 * 512))


def sim_error():
    return var("sim_error", ctypes.c_char * 256).value.decode()


def tx_log():
    return var("sim_tx_log", ctypes.c_char * 8192).value.decode()


def app_image(size, seed=1):
    """Random image whose first 8 bytes (when they fit) are a valid vector table."""
    data = random.Random(seed).randbytes(size)
    return (struct.pack("<II", APP_MSP, APP_RESET) + data[8:])[:size] if size >= 8 else data


def header(image, crc=None):
    """Size + CRC32 announcement sent after UPDATE (Bonus B)."""
    return struct.pack("<II", len(image), zlib.crc32(image) if crc is None else crc)


def install_app():
    """Leave a valid application vector table at 0x08010000."""
    write_flash(APP_BASE, struct.pack("<II", APP_MSP, APP_RESET))


def run_main(max_ms=60_000, button_ms=NEVER, inject_ms=NEVER, inject=b"",
             host_gone_ms=NEVER, unplug_ms=NEVER):
    """Run the real bootloader main() with a scripted scenario (1 loop pass = 1 ms)."""
    global trap_ok
    put("sim_max_ms", get("sim_tick") + max_ms)
    for name, value in (("sim_button_ms", button_ms), ("sim_inject_ms", inject_ms),
                        ("sim_host_gone_ms", host_gone_ms), ("sim_unplug_ms", unplug_ms)):
        put(name, value)
    ctypes.memmove(var("sim_inject_buf", ctypes.c_uint8 * 256), inject, len(inject))
    put("sim_inject_len", len(inject))
    trap_ok = lib.sim_install_entry_trap() == 0
    return lib.sim_run_main()


class Link:
    """Host end of the USB CDC link, speaking the bootloader protocol directly."""

    def __init__(self, packet=64):
        self.packet = packet
        self.buf = ctypes.create_string_buffer(64)

    def send(self, data):
        lib.sim_rx_packets(data, len(data), self.packet)

    def reply(self, wait_ms=20_000):
        for _ in range(wait_ms):
            n = lib.sim_tx_take(self.buf, 64)
            if n:
                return self.buf.raw[:n].decode()
            lib.sim_step(1)
        return None

    def transfer(self, image, chunk=256, crc=None):
        self.send(b"UPDATE")
        replies = [self.reply()]
        if replies[-1] != "UPDATE_OK\n":
            return replies
        self.send(header(image, crc))
        replies.append(self.reply())
        for offset in range(0, len(image), chunk):
            if replies[-1] not in ("SIZE_OK\n", "CHUNK_OK\n"):
                break
            part = image[offset:offset + chunk]
            self.send(struct.pack("<H", len(part)) + part)
            replies.append(self.reply())
        return replies


def expected_replies(size):
    chunks = -(-size // 256)
    return ["UPDATE_OK\n", "SIZE_OK\n"] + ["CHUNK_OK\n"] * (chunks - 1) + ["RECEIVED\n"]


class FakeSerial:
    """Stands in for serial.Serial. Writes become USB OUT packets to the
    simulated bootloader; reads wait in simulated time for its replies."""

    instances = []

    def __init__(self, port, baudrate=9600, timeout=None, write_timeout=None):
        self.port, self.timeout, self.is_open = port, timeout, True
        self.writes, self.inbuf = [], b""
        self.unanswered = self.max_unanswered = 0
        FakeSerial.instances.append(self)
        self._pull()             # a reply already queued on the device arrives once the port opens

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.is_open = False
        return False

    def _pull(self):
        buf = ctypes.create_string_buffer(64)
        n = lib.sim_tx_take(buf, 64)
        self.inbuf += buf.raw[:n]
        return n > 0

    def write(self, data):
        data = bytes(data)
        self.writes.append(data)
        self.unanswered += len(data)
        self.max_unanswered = max(self.max_unanswered, self.unanswered)
        lib.sim_rx(data, len(data))
        return len(data)

    def flush(self):
        pass

    def reset_input_buffer(self):
        self.inbuf = b""

    def readline(self):
        start = get("sim_tick")
        while b"\n" not in self.inbuf:
            if get("sim_tick") - start >= self.timeout * 1000:
                break
            if not self._pull():
                lib.sim_step(1)
        line, sep, self.inbuf = self.inbuf.partition(b"\n")
        if sep:
            self.unanswered = 0
        return line + sep


def sim_sleep(seconds):
    """time.sleep for the host script: the board keeps running meanwhile."""
    port = FakeSerial.instances[-1] if FakeSerial.instances and FakeSerial.instances[-1].is_open else None
    for _ in range(int(seconds * 1000)):
        if port:
            port._pull()
        lib.sim_step(1)


def run_script(image, ports=None, serial_cls=FakeSerial, **kwargs):
    """Run the real firmware_sender.send_firmware() against the simulation."""
    if fs is None:
        raise unittest.SkipTest("pyserial not installed")
    ports = ports or [
        types.SimpleNamespace(device="COM3", vid=0x0483, pid=0x374B, description="ST-Link VCP"),
        types.SimpleNamespace(device="COM7", vid=0x0483, pid=0x5740, description="Lab3 bootloader"),
    ]
    FakeSerial.instances.clear()
    out = io.StringIO()
    with tempfile.TemporaryDirectory() as tmp:
        bin_path = Path(tmp) / "Lab3_Application.bin"
        bin_path.write_bytes(image)
        with mock.patch.object(fs, "FIRMWARE_PATH", bin_path), \
             mock.patch.object(fs.serial, "Serial", serial_cls), \
             mock.patch.object(fs.list_ports, "comports", lambda: ports), \
             mock.patch.object(fs.time, "sleep", sim_sleep), \
             contextlib.redirect_stdout(out):
            fs.send_firmware(**kwargs)
    return out.getvalue()


class SimTest(unittest.TestCase):
    def setUp(self):
        lib.sim_reset()

    def tearDown(self):
        self.assertEqual(sim_error(), "", "simulation detected flash/USB misuse")

    def assertHandoff(self, msp=APP_MSP, entry=APP_RESET):
        """Requirement 2/4 hand-off: VTOR, MSP, branch to reset handler, done cleanly."""
        self.assertEqual(get("sim_jump_vtor"), APP_BASE, "VTOR not relocated to 0x08010000")
        self.assertEqual(get("sim_jump_msp"), msp, "MSP not loaded from the application's vector table")
        if trap_ok:
            self.assertEqual(get("sim_entered"), entry, "did not branch to the application's reset handler")
        self.assertFalse(get("sim_jump_irq_enabled", ctypes.c_int), "interrupts enabled while VTOR/MSP changed")
        self.assertEqual(get("sim_jump_systick_ctrl"), 0, "bootloader SysTick still running at hand-off")
        self.assertTrue(get("sim_jump_nvic_cleared", ctypes.c_int), "NVIC interrupts not disabled/cleared")
        self.assertTrue(get("sim_jump_usb_stopped", ctypes.c_int), "USB not shut down before the jump")
        self.assertTrue(get("sim_jump_flash_locked", ctypes.c_int), "flash left unlocked for the application")


# --------------------------------------------------------------------------
# Requirement 1: open the USB port and enter update mode
# --------------------------------------------------------------------------
class Req1UpdateMode(SimTest):
    def test_usb_cdc_stack_started_at_boot(self):
        self.assertEqual(run_main(max_ms=100), STAYED)
        self.assertEqual(get("sim_usb_init_calls", ctypes.c_int), 1)

    def test_launches_installed_app_when_no_update_arrives_in_window(self):
        install_app()
        self.assertEqual(run_main(), JUMPED)
        self.assertEqual(get("sim_jump_tick"), WINDOW_MS, "launched before/after the 10 s window")
        self.assertHandoff()

    def test_waits_indefinitely_without_a_valid_app(self):
        for old_contents in (b"\xff" * 8, b"\xa5" * 8):          # erased / garbage
            with self.subTest(old_contents=old_contents[:1]):
                lib.sim_reset()
                write_flash(APP_BASE, old_contents)
                self.assertEqual(run_main(max_ms=120_000), STAYED)

    def test_update_command_keeps_bootloader_in_update_mode(self):
        install_app()
        self.assertEqual(run_main(inject_ms=2_000, inject=b"UPDATE"), STAYED)
        self.assertTrue(tx_log().startswith("UPDATE_OK\n"))

    def test_end_of_image_found_from_length_prefix_for_any_size(self):
        for size in (1, 7, 8, 9, 255, 256, 257, 1000, 5003):
            with self.subTest(size=size):
                lib.sim_reset()
                self.assertEqual(Link().transfer(app_image(size, seed=size)), expected_replies(size))
                self.assertEqual(lib.sim_task(), 1, "bootloader did not finish when the announced size arrived")

    def test_any_usb_packet_split_is_accepted(self):
        for packet in (1, 3, 64):
            with self.subTest(packet=packet):
                lib.sim_reset()
                image = app_image(700, seed=packet)
                self.assertEqual(Link(packet).transfer(image)[-1], "RECEIVED\n")
                self.assertEqual(flash(APP_BASE, len(image)), image)

    def test_stalled_transfer_times_out_and_accepts_a_new_update(self):
        link = Link()
        link.send(b"UPDATE")
        link.reply()
        link.send(header(bytes(1000)))
        link.reply()
        link.send(struct.pack("<H", 256) + bytes(100))             # host stops mid-chunk
        self.assertEqual(link.reply(wait_ms=16_000), "ERROR\n")
        lib.sim_step(1)
        image = app_image(1000)
        self.assertEqual(link.transfer(image), expected_replies(1000))
        self.assertEqual(flash(APP_BASE, 1000), image)

    def test_bad_command_or_size_rejected_without_erasing(self):
        link = Link()
        link.send(b"HELLO!")
        self.assertEqual(link.reply(), "ERROR\n")
        lib.sim_step(1)
        for size in (0, APP_MAX + 1):
            link.send(b"UPDATE")
            self.assertEqual(link.reply(), "UPDATE_OK\n")
            link.send(struct.pack("<I", size))
            self.assertEqual(link.reply(), "ERROR\n")
            lib.sim_step(1)
        self.assertEqual(sum(erases()), 0)


# --------------------------------------------------------------------------
# Requirement 2: overwrite the application firmware
# --------------------------------------------------------------------------
class Req2FlashProgramming(SimTest):
    def test_erases_exactly_the_480_application_pages(self):
        link = Link()
        link.send(b"UPDATE")
        link.reply()
        link.send(header(bytes(8)))
        self.assertEqual(link.reply(), "SIZE_OK\n")
        first = (APP_BASE - FLASH_BASE) // PAGE                     # page 32
        e = erases()
        self.assertEqual(e[:first], [0] * first, "bootloader pages erased")
        self.assertEqual(e[first:], [1] * (512 - first), "application pages not each erased once")
        self.assertEqual(sum(e), APP_MAX // PAGE)
        self.assertTrue(lib.sim_bootloader_region_intact())

    def test_image_programmed_exactly_with_erased_tail(self):
        # The simulation also fails the test if any write is unaligned, not a
        # double word, outside 0x08010000-0x080FFFFF, onto unerased flash, or
        # made while flash is locked.
        for size in (1, 7, 8, 13, 256, 1000, 9672, APP_MAX):
            with self.subTest(size=size):
                lib.sim_reset()
                image = app_image(size, seed=size)
                self.assertEqual(Link().transfer(image)[-1], "RECEIVED\n")
                self.assertEqual(flash(APP_BASE, size), image)
                self.assertEqual(flash(APP_BASE + size, APP_MAX - size), b"\xff" * (APP_MAX - size))
                self.assertEqual(get("sim_programs"), -(-size // 8), "not one program per double word")
                self.assertTrue(lib.sim_bootloader_region_intact(), "bootloader region modified")
                self.assertEqual(sim_error(), "")

    def test_flash_relocked_after_success_and_failures(self):
        Link().transfer(app_image(300))
        self.assertEqual(get("sim_flash_locked", ctypes.c_int), 1, "after success")

        lib.sim_reset()
        put("sim_fail_program_at", 5, ctypes.c_int32)
        self.assertEqual(Link().transfer(app_image(300))[-1], "ERROR\n")
        self.assertEqual(get("sim_flash_locked", ctypes.c_int), 1, "after program failure")

        lib.sim_reset()
        put("sim_fail_erase", 1, ctypes.c_int)
        self.assertEqual(Link().transfer(app_image(300))[-1], "ERROR\n")
        self.assertEqual(get("sim_flash_locked", ctypes.c_int), 1, "after erase failure")

    def test_hands_off_to_new_application_on_button_after_transfer(self):
        self.assertEqual(Link().transfer(app_image(2000))[-1], "RECEIVED\n")
        press = get("sim_tick") + 2_000
        self.assertEqual(run_main(button_ms=press), JUMPED)
        self.assertEqual(get("sim_jump_tick"), press, "did not launch when the button was pressed")
        self.assertHandoff()

    def test_new_image_waits_for_button_past_the_update_window(self):
        self.assertEqual(Link().transfer(app_image(2000))[-1], "RECEIVED\n")
        self.assertEqual(run_main(max_ms=3 * WINDOW_MS), STAYED,
                         "launched a new image without the User button")

    def test_new_update_cancels_a_ready_image(self):
        self.assertEqual(Link().transfer(app_image(2000))[-1], "RECEIVED\n")
        press = get("sim_tick") + 2_000
        self.assertEqual(run_main(inject_ms=press - 1_000, inject=b"UPDATE", button_ms=press,
                                  max_ms=20_000), STAYED,
                         "button launched an image that a new update is overwriting")


# --------------------------------------------------------------------------
# Requirement 3: transmit the binary file from Python
# --------------------------------------------------------------------------
class Req3PythonHost(SimTest):
    def test_opens_the_bootloader_port_found_by_usb_id(self):
        run_script(app_image(100))
        self.assertEqual(FakeSerial.instances[0].port, "COM7")

    def test_sends_whole_bin_file_and_flash_matches(self):
        for size in (1, 777, 9672):
            with self.subTest(size=size):
                lib.sim_reset()
                image = app_image(size, seed=size)
                out = run_script(image)
                self.assertEqual(flash(APP_BASE, size), image)
                self.assertIn("completed successfully", out)

    def test_start_signalled_with_update_command_then_size(self):
        image = app_image(600)
        run_script(image)
        writes = FakeSerial.instances[0].writes
        self.assertEqual(writes[:2], [b"UPDATE", header(image)])

    def test_paced_one_acknowledged_chunk_at_a_time(self):
        run_script(app_image(5000))
        self.assertLessEqual(FakeSerial.instances[0].max_unanswered, 2 + 256)
        self.assertFalse(lib.sim_overflowed(), "bootloader receive buffer overflowed")

    def test_waits_through_the_full_flash_erase(self):
        run_script(app_image(100))                   # simulated erase: 480 pages x 25 ms = 12 s
        lib.sim_reset()                              # control: a 5 s read timeout must fail
        short = lambda port, baudrate, timeout=None, write_timeout=None: \
            FakeSerial(port, baudrate, timeout=5, write_timeout=write_timeout)
        with self.assertRaisesRegex(RuntimeError, "SIZE_OK"):
            run_script(app_image(100), serial_cls=short)

    def test_rejects_empty_or_oversized_file_before_opening_port(self):
        for image in (b"", bytes(APP_MAX + 1)):
            with self.subTest(size=len(image)):
                with self.assertRaises(ValueError):
                    run_script(image)
                self.assertEqual(FakeSerial.instances, [])

    def test_reports_a_bootloader_error(self):
        put("sim_fail_erase", 1, ctypes.c_int)
        with self.assertRaisesRegex(RuntimeError, "SIZE_OK.*ERROR"):
            run_script(app_image(100))


# --------------------------------------------------------------------------
# Requirement 4: User button launches the application
# --------------------------------------------------------------------------
class Req4UserButton(SimTest):
    def test_button_launches_installed_app_while_waiting(self):
        install_app()
        self.assertEqual(run_main(button_ms=3_000), JUMPED)
        self.assertEqual(get("sim_jump_tick"), 3_000)
        self.assertHandoff()

    def test_button_ignored_without_a_valid_app(self):
        self.assertEqual(run_main(button_ms=1_000, max_ms=30_000), STAYED)

    def test_button_is_ignored_after_update_starts(self):
        install_app()
        self.assertEqual(run_main(inject_ms=1_000, inject=b"UPDATE", button_ms=5_000), STAYED)

    def test_button_is_ignored_after_host_abandons_a_transfer(self):
        install_app()
        self.assertEqual(run_main(inject_ms=1_000, inject=b"UPDATE", host_gone_ms=1_500,
                                  button_ms=30_000), STAYED)

    def test_button_is_ignored_after_usb_unplugged_mid_transfer(self):
        install_app()
        self.assertEqual(run_main(inject_ms=1_000, inject=b"UPDATE", unplug_ms=1_500,
                                  button_ms=30_000), STAYED)


# --------------------------------------------------------------------------
# Bonus B: verify the written image with a CRC32
# --------------------------------------------------------------------------
class BonusBCrc(SimTest):
    def test_bootloader_crc_matches_python_zlib(self):
        # Every successful transfer in this suite already relies on this; check
        # awkward sizes explicitly, including a full 960 KB image.
        for size in (1, 3, 8, 255, 4097, APP_MAX):
            with self.subTest(size=size):
                lib.sim_reset()
                self.assertEqual(Link().transfer(app_image(size, seed=size))[-1], "RECEIVED\n")

    def test_corrupted_image_rejected_and_never_launched(self):
        image = app_image(3000)
        corrupted_crc = zlib.crc32(image) ^ 0x1
        self.assertEqual(Link().transfer(image, crc=corrupted_crc)[-1], "CRC_ERROR\n")
        self.assertEqual(lib.sim_app_valid(), 0, "corrupt image still has a launchable vector table")
        self.assertEqual(get("sim_flash_locked", ctypes.c_int), 1, "flash left unlocked after CRC failure")
        self.assertTrue(lib.sim_bootloader_region_intact())
        self.assertEqual(lib.sim_task(), 0, "CRC failure reported as a completed update")
        self.assertEqual(run_main(button_ms=get("sim_tick") + 500, max_ms=30_000), STAYED,
                         "User button launched an image that failed its CRC")
        lib.sim_reboot()                                            # reset: timeout must not launch it either
        self.assertEqual(run_main(max_ms=30_000), STAYED)

    def test_new_update_after_crc_failure_succeeds(self):
        image = app_image(2000)
        self.assertEqual(Link().transfer(image, crc=0)[-1], "CRC_ERROR\n")
        lib.sim_step(1)
        self.assertEqual(Link().transfer(image), expected_replies(2000))
        self.assertEqual(flash(APP_BASE, 2000), image)
        self.assertEqual(lib.sim_app_valid(), 1)

    def test_python_reports_crc_mismatch(self):
        if fs is None:
            self.skipTest("pyserial not installed")
        with mock.patch.object(fs.zlib, "crc32", lambda data: 0xDEADBEEF):
            with self.assertRaisesRegex(RuntimeError, "CRC32 mismatch"):
                run_script(app_image(1500))
        self.assertEqual(lib.sim_app_valid(), 0)

    def test_bad_crc_demo_option_is_rejected_then_good_run_recovers(self):
        image = app_image(2500)
        out = run_script(image, bad_crc=True)
        self.assertIn("rejected the image", out)
        self.assertEqual(lib.sim_app_valid(), 0, "bad-CRC image left launchable")
        self.assertEqual(run_main(button_ms=get("sim_tick") + 500, max_ms=20_000), STAYED)
        out = run_script(image)                                     # normal run fixes it
        self.assertIn("completed successfully", out)
        self.assertEqual(flash(APP_BASE, len(image)), image)
        self.assertEqual(lib.sim_app_valid(), 1)


# --------------------------------------------------------------------------
# Success criteria, simulated end to end with the real application image
# --------------------------------------------------------------------------
class SuccessCriteria(SimTest):
    def test_update_launch_then_second_update(self):
        bin_path = APP / "build/Debug/Lab3_Application.bin"
        if not bin_path.exists():
            self.skipTest("build Lab3_Application first")
        first = bin_path.read_bytes()
        msp, entry = struct.unpack_from("<II", first)

        run_script(first)                                           # run the Python script
        self.assertEqual(flash(APP_BASE, len(first)), first)
        press = get("sim_tick") + 1_000
        self.assertEqual(run_main(button_ms=press), JUMPED)         # press User button -> app starts
        self.assertEqual(get("sim_jump_tick"), press)
        self.assertHandoff(msp, entry)

        second = bytearray(first)                                   # "modify and rebuild"
        second[len(second) // 2] ^= 0xFF
        second = bytes(second)
        lib.sim_reboot()                                            # board reset -> bootloader
        run_script(second)
        self.assertEqual(flash(APP_BASE, len(second)), second)

        lib.sim_reboot()                                            # reset, then User button
        self.assertEqual(run_main(button_ms=500), JUMPED)
        self.assertEqual(get("sim_jump_tick"), 500)
        self.assertHandoff(msp, entry)


# --------------------------------------------------------------------------
# Recovery: an interrupted run must not block the next one
# --------------------------------------------------------------------------
class Recovery(SimTest):
    def test_script_rerun_after_aborted_transfer(self):
        link = Link()                                               # first run, then Ctrl+C
        link.send(b"UPDATE")
        link.reply()
        link.send(header(bytes(4000)))
        link.reply()
        for _ in range(16_000):                                     # board times out; its ERROR
            lib.sim_step(1)                                         # reply waits, unread
        image = app_image(3000)
        run_script(image)
        self.assertEqual(flash(APP_BASE, 3000), image)


# --------------------------------------------------------------------------
# Build outputs needed for the success criteria
# --------------------------------------------------------------------------
def ld_flash_region(path):
    m = re.search(r"FLASH\s*\(rx\)\s*:\s*ORIGIN\s*=\s*(0x[0-9A-Fa-f]+)\s*,\s*LENGTH\s*=\s*(\d+)K", path.read_text(encoding="utf-8", errors="replace"))
    return int(m.group(1), 16), int(m.group(2)) * 1024


def elf_load_segments(path):
    data = path.read_bytes()
    phoff, = struct.unpack_from("<I", data, 0x1C)
    phentsize, phnum = struct.unpack_from("<HH", data, 0x2A)
    segments = []
    for i in range(phnum):
        p_type, offset, _, paddr, filesz, _, _, _ = struct.unpack_from("<8I", data, phoff + i * phentsize)
        if p_type == 1 and filesz:
            segments.append((paddr, data[offset:offset + filesz]))
    return segments


def require(path):
    if not path.exists():
        raise unittest.SkipTest(f"{path.relative_to(ROOT)} not built")
    return path


class BuildOutputs(unittest.TestCase):
    def test_linker_scripts_split_flash_at_0x08010000(self):
        self.assertEqual(ld_flash_region(BOOT / "STM32L496xx_FLASH.ld"), (FLASH_BASE, APP_BASE - FLASH_BASE))
        self.assertEqual(ld_flash_region(APP / "STM32L496xx_FLASH.ld"), (APP_BASE, APP_MAX))
        main_h = (BOOT / "Core/Inc/main.h").read_text(encoding="utf-8", errors="replace")
        self.assertRegex(main_h, r"#define\s+APP_ADDRESS\s+0x08010000")

    def test_built_bootloader_fits_below_application(self):
        for paddr, data in elf_load_segments(require(BOOT / "build/Debug/Lab3_Bootloader.elf")):
            self.assertGreaterEqual(paddr, FLASH_BASE)
            self.assertLessEqual(paddr + len(data), APP_BASE)

    def test_application_bin_is_current_flashable_image(self):
        segments = elf_load_segments(require(APP / "build/Debug/Lab3_Application.elf"))
        binary = require(APP / "build/Debug/Lab3_Application.bin").read_bytes()
        start = min(p for p, _ in segments)
        image = bytearray(max(p + len(d) for p, d in segments) - start)
        for paddr, data in segments:
            image[paddr - start:paddr - start + len(data)] = data
        self.assertEqual(start, APP_BASE, "application not linked at 0x08010000")
        self.assertEqual(binary, bytes(image), ".bin is stale or not the ELF's flash image")
        msp, entry = struct.unpack_from("<II", binary)
        self.assertTrue(SRAM1_START < msp <= SRAM1_END, f"initial MSP 0x{msp:08X}")
        self.assertTrue(APP_BASE <= entry < FLASH_END and entry & 1, f"reset handler 0x{entry:08X}")

    def test_application_leaves_vtor_to_the_bootloader(self):
        text = (APP / "Core/Src/system_stm32l4xx.c").read_text(encoding="utf-8", errors="replace")
        if re.search(r"^\s*#define\s+USER_VECT_TAB_ADDRESS", text, re.M):
            self.assertRegex(text, r"#define\s+VECT_TAB_OFFSET\s+0x0*10000U?")


if __name__ == "__main__":
    unittest.main()
