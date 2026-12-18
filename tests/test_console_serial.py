#!/usr/bin/env python3
"""Boot the serial-selected image and required-driver refusal images.

The serial shell and its monitor child exchange all console text on SIO.
Required-driver absence or initializer refusal halts before launcher entry.
Corrupt recovery metadata halts before any driver endpoint is registered.
"""

import json
import os
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(ROOT, "tools"))

import romfspack  # noqa: E402
from replay import SHELL_PROMPT, STEP_LIMIT  # noqa: E402
from test_console_acceptance import (  # noqa: E402
    BANNER, PROMPT, ConsoleReplayBase)

# The launcher's line when the boot program returns: the shell reports
# its status and starts again (the production policy).
SHELL_EXIT = b"boot: /system/shell.exe exit 0\r\n"

# Driver names in the serial production manifest order.
DRIVER_SET = ("sio", "ioc", "hid", "v9958", "console-serial", "timer",
              "joy", "iocfat")

CONSOLE_DRIVER_OK = b"console: driver OK\r\n"
SERIAL_SYSINFO = \
    b"system: abi 02 common E000\r\n"
# The executive's dispatch counters, one line below the platform rows:
# nothing unexpected or unclaimed, and the last source dispatched is the
# timer driver's tick (IRQ_CTC2, 2), the one interrupt the image runs
# while the monitor waits for its input.
SERIAL_IRQ_LINE = \
    b"irq: unexpected 0000 unclaimed 0000 last 02\r\n"

# The required driver's failure: the loader names the image it could not
# find, the nucleus reports the manifest failure and stops.
LOADER_NO_IMAGE = b"driver loader: console-serial.mod: no image\r\n"
MANIFEST_UNAVAILABLE = b"drivers: unavailable 0x05\r\n"
CONSOLE_DRIVER_FAILED = b"console: driver failed\r\n"

# The init-status refusal: the image loaded, its init
# returned non-zero, and the loader's failure line names it.
LOADER_INVALID = b"driver loader: init_fail.mod: invalid\r\n"
# One endpoint row's size, from the shared channel-core layout.
with open(os.path.join(ROOT, "kernel", "ipc", "ipc_layout.h")) as _layout:
    IPC_EP_SIZE = next(int(line.split()[2].rstrip("u"), 0)
                       for line in _layout
                       if line.startswith("#define IPC_EP_SIZE "))


class SerialBase(ConsoleReplayBase):
    """Boot one `console-serial` image with the emulated peers.

    All three images are smoke images: the kernel holds its banner until the
    host sync sequence arrives (tools/serial_smoke.py sends it on every
    open), so the replay preloads the same two bytes."""

    HOST_SYNC = b"\xaa\x55"

    def assert_driver_set(self, z, selected, installed):
        """Read back the installed endpoint rows for this checked link: a
        row is installed when its CODE3 page (byte 0 of the IPC_EP_SIZE-byte
        row) is nonzero."""
        self.assertEqual(self.checked_link["driver_order"], list(selected))
        rows = self.syms["_ipc_ep"]
        for name in selected:
            for endpoint in self.checked_link["drivers"][name]["endpoints"]:
                with self.subTest(driver=name, endpoint=endpoint["number"]):
                    code3, = self.nucleus_bytes(
                        z, rows + IPC_EP_SIZE * endpoint["number"], 1)
                    self.assertEqual(bool(code3), name in installed)

    def run_to_halt(self, z):
        launcher = self.syms["_kernel_boot_launcher"] & 0xFFFF
        home = self.checked_link["contexts"]["system"]["pages"]
        backing = (home[launcher >> 13] << 13) | (launcher & 0x1FFF)

        def reject_launcher(_):
            self.assertFalse(z.mapper.map_enable and z.mapper.dat_bank == 0 and
                             z.mapper.physical(launcher) == backing,
                             "launcher executed after a terminal startup refusal")

        self.assertIsNotNone(self.drive(z, STEP_LIMIT, {launcher}, reject_launcher,
                                         tick=lambda _: z.halted))
        self.assertTrue(z.halted)
        self.assertFalse(z.iff1)

    def manifest_names(self):
        """The store manifest tools/systemgen.py wrote for this image."""
        path = os.path.join(ROOT, self.IMAGE_SUBDIR, "sys", "store.json")
        with open(path) as handle:
            return [entry["name"] for entry in json.load(handle)["files"]]

    def store_entries(self):
        path = os.path.join(ROOT, self.IMAGE_SUBDIR, "sys", "recovery.romfs")
        with open(path, "rb") as handle:
            _header, entries = romfspack.parse_image(handle.read())
        return {entry["name"]: entry for entry in entries}

    def boot_serial_to_prompt(self, z, limit=STEP_LIMIT,
                              prompt=SHELL_PROMPT):
        """Step until `prompt` appears on the serial lane."""
        for step in range(limit):
            z.step()
            if step % 0x1FFF == 0:
                self.pump(z)
                if prompt.encode("ascii") in bytes(z.sio_tx):
                    return step
        raise AssertionError("no %r prompt on the serial lane "
                             "(PC=%04X, tail=%r)"
                             % (prompt, z.pc, bytes(z.sio_tx)[-160:]))

    def type_serial(self, z, text, expect, limit=STEP_LIMIT):
        """Queue a line on the serial input lane and wait for its output.

        The console-serial variant's input is the SERIAL driver, so the
        bytes travel on SIO0/B (z.sio_rx), not the HID queue."""
        start = len(z.sio_tx)
        z.sio_rx.extend(text)
        for step in range(limit):
            z.step()
            if step % 0x1FFF == 0:
                self.pump(z)
                if expect in bytes(z.sio_tx[start:]):
                    return
        raise AssertionError("%r did not follow %r (tail=%r)"
                             % (expect, text,
                                bytes(z.sio_tx[start:])[-160:]))

class TestSerialVariant(SerialBase):
    """`build-console-serial-selftest`: the other CONSOLE driver."""

    IMAGE_SUBDIR = "build-console-serial-selftest"
    IMAGE_NAME = "konaos-console-serial-selftest.bin"

    def test_the_shell_runs_on_the_serial_lane(self):
        z = self.start()
        self.boot_serial_to_prompt(z)
        sio = bytes(z.sio_tx)
        trace = self.read_trace(z)

        self.assert_driver_set(z, DRIVER_SET, DRIVER_SET)
        self.assertNotIn(b": unavailable 0x", sio)

        # The whole dynamic console is this lane: the boot line and the
        # boot program's prompt.  The launcher writes nothing until the
        # run ends.
        self.assertIn(CONSOLE_DRIVER_OK, sio)
        self.assertIn(SHELL_PROMPT.encode("ascii"), sio)
        self.assertNotIn(b"console: unbound", sio)
        self.assertNotIn(CONSOLE_DRIVER_FAILED, sio)
        self.assertNotIn(b"boot: ", sio)

        # The V9958 driver is loaded but the console never routes to it:
        # no console text may appear in the glyph trace.
        self.assertNotIn(SHELL_PROMPT, trace)
        self.assertNotIn(BANNER, trace)
        self.assertNotIn(PROMPT, trace)

        # Typing on the serial lane reaches the shell through the
        # console: the CWD row comes back on the same lane.
        self.type_serial(z, b"pwd\r", b"/\r\n")

        # The store's monitor runs as the shell's child and answers its
        # `r` on the same lane; `q` returns to the shell, not the
        # launcher.  The wait is on the row the `R` block ends with, so
        # the whole block is on the lane when both are asserted.
        self.type_serial(z, b"monitor\r", PROMPT.encode("ascii"))
        self.type_serial(z, b"r\r", SERIAL_IRQ_LINE)
        self.assertIn(SERIAL_SYSINFO, bytes(z.sio_tx))
        self.assertIn(SERIAL_IRQ_LINE, bytes(z.sio_tx))
        self.type_serial(z, b"q\r", SHELL_PROMPT.encode("ascii"))
        self.assertNotIn(b"boot: ", bytes(z.sio_tx))

        # `exit` ends the run: the launcher reports the status and starts
        # the shell again (the production policy).
        start = len(z.sio_tx)
        self.type_serial(z, b"exit\r", SHELL_EXIT)
        after_exit = bytes(z.sio_tx).index(SHELL_EXIT, start) + len(SHELL_EXIT)
        self.run_until(z, [SHELL_PROMPT], since=after_exit, limit=STEP_LIMIT)

    def test_store_carries_the_serial_console(self):
        entries = self.store_entries()
        self.assertEqual(sorted(entries), sorted(self.manifest_names()))
        self.assertIn("console-serial.mod", entries)
        self.assertIn("shell.exe", entries)
        self.assertIn("monitor.exe", entries)

    def test_corrupt_recovery_header_stops_before_driver_loading(self):
        # Change only the first magic byte of the normally packed serial ROM.
        image = bytearray(self.image)
        geometry = self.geometry()
        first = geometry["first_page"] * geometry["page_size"]
        self.assertEqual(image[first:first + 4], b"KRFS")
        image[first] = ord("!")
        self.image = bytes(image)
        z = self.start()
        self.run_to_halt(z)
        sio = bytes(z.sio_tx)
        self.assertIn(b"header 21 52 46 53", sio)
        self.assertIn(b"PANIC: romfs: corrupt recovery image\r\n", sio)
        self.assert_driver_set(z, DRIVER_SET, ())
        self.assertNotIn(b"driver loader:", sio)
        self.assertNotIn(CONSOLE_DRIVER_OK, sio)
        self.assertNotIn(b"boot: ", sio)
        self.assertNotIn(PROMPT.encode("ascii"), sio)


class TestRequiredConsoleFailure(SerialBase):
    """`build-console-serial-fail-selftest`: the required driver is absent
    from the store, so the boot must fail explicitly on the early console."""

    IMAGE_SUBDIR = "build-console-serial-fail-selftest"
    IMAGE_NAME = "konaos-console-serial-fail-selftest.bin"

    def test_boot_fails_explicitly_on_the_missing_console(self):
        z = self.start()
        self.run_to_halt(z)
        sio = bytes(z.sio_tx)

        # Every image before the console loaded; the console image the
        # manifest names is not in the store.
        self.assert_driver_set(z, DRIVER_SET, DRIVER_SET[:4])
        self.assertIn(LOADER_NO_IMAGE, sio)
        self.assertIn(MANIFEST_UNAVAILABLE, sio)
        self.assertIn(CONSOLE_DRIVER_FAILED, sio)

        # No fallback and no launcher: the console is not up, the monitor
        self.assertNotIn(BANNER.encode("ascii"), sio)
        self.assertNotIn(PROMPT.encode("ascii"), sio)
        self.assertNotIn(b"boot: ", sio)

        after = len(sio)
        for _ in range(20000):
            z.step()
        self.assertEqual(len(bytes(z.sio_tx)), after)

    def test_store_omits_only_the_console_image(self):
        entries = self.store_entries()
        self.assertEqual(sorted(entries), sorted(self.manifest_names()))
        self.assertNotIn("console-serial.mod", entries)

        # The boot manifest still lists the console: the store is what is
        # incomplete, which is the failure this image exercises.
        with open(os.path.join(ROOT, self.IMAGE_SUBDIR, "sys", "modules",
                               "drivers.man"), "rb") as handle:
            data = handle.read()
        listed = [data[i:i + 24].split(b"\0")[0].decode()
                  for i in range(0, len(data), 24)]
        self.assertEqual(listed, [name + ".mod" for name in DRIVER_SET])


class TestRequiredConsoleInitFailure(SerialBase):
    """`build-driver-init-fail-selftest`: the one
    required driver image's init refuses, so the boot must fail explicitly
    on the early console through the loader's init-status branch."""

    IMAGE_SUBDIR = "build-driver-init-fail-selftest"
    IMAGE_NAME = "konaos-driver-init-fail-selftest.bin"

    def test_boot_fails_on_the_refusing_driver(self):
        z = self.start()
        init = self.syms["_init_fail_init"]
        self.assertEqual(self.checked_link["drivers"]["init_fail"]["init"],
                         init & 0xFFFF)
        self.assertIsNotNone(self.drive(
            z, STEP_LIMIT, {init & 0xFFFF},
            lambda _: True if self.driver_here(z, init) else None))
        return_pc = z.rd16(z.sp)

        def returned(_):
            if z.mapper.dat_bank == 0 and z.mapper.physical(return_pc) == self.nucleus_address(return_pc):
                return True
            return None

        self.assertIsNotNone(self.drive(z, STEP_LIMIT, {return_pc}, returned))
        self.assertEqual(z.a, 1)
        self.run_to_halt(z)
        sio = bytes(z.sio_tx)

        # The image was read (the manifest named it), then its init
        # refused: the loader's failure line names it and the nucleus
        # stops the boot before the launcher (5.3).
        self.assertIn(LOADER_INVALID, sio)
        self.assertIn(CONSOLE_DRIVER_FAILED, sio)
        selected = DRIVER_SET + ("init_fail",)
        self.assert_driver_set(z, selected, selected)

        # Installed endpoints remain, but no console-ready or launcher output
        # follows the terminal initialization failure.
        self.assertNotIn(CONSOLE_DRIVER_OK, sio)
        self.assertNotIn(b"console: unbound", sio)
        self.assertNotIn(BANNER.encode("ascii"), sio)
        self.assertNotIn(b"boot: ", sio)

        after = len(sio)
        for _ in range(20000):
            z.step()
        self.assertEqual(len(bytes(z.sio_tx)), after)

    def test_store_and_manifest_carry_the_refusing_driver(self):
        entries = self.store_entries()
        self.assertEqual(sorted(entries), sorted(self.manifest_names()))
        self.assertIn("init_fail.mod", entries)

        # The refusing driver is the last required image in the manifest.
        with open(os.path.join(ROOT, self.IMAGE_SUBDIR, "sys", "modules",
                               "drivers.man"), "rb") as handle:
            data = handle.read()
        listed = [data[i:i + 24].split(b"\0")[0].decode()
                  for i in range(0, len(data), 24)]
        self.assertEqual(listed, [name + ".mod" for name in DRIVER_SET] + ["init_fail.mod"])
        row = self.checked_link["drivers"]["init_fail"]
        self.assertEqual(len(row["endpoints"]), 1)
        self.assertEqual(row["publications"], [])


if __name__ == "__main__":
    unittest.main()
