"""The example driver of docs/driver-example.md, with a loopback plug.

Boots the image of `make rs232-image`, runs `tests/rs232/rs232.c` from the
card and checks its lines. SIO0/A and its clock are modelled here: the wire
returns every byte one character later, and the receiver holds three.
"""

import os
import sys
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
sys.path.insert(0, os.path.join(ROOT, "tests"))

from tests.required import require  # noqa: E402
from test_hwtest_sim import HwtestReplay  # noqa: E402

IMAGE = os.path.join(ROOT, "build-rs232", "konaos.bin")
PROGRAM = os.path.join(ROOT, "build", "sys", "user", "rs232.exe")
STEP_LIMIT = 60_000_000

LINES = [
    "rs232: bind 0 type 1",
    "rs232: info 0 01 20 21 80 25 00 00",
    "rs232: putc 0",
    "rs232: back 1 K",
    "rs232: write 3",
    "rs232: back 3 ona",
    "rs232: empty 0 -9 0",
    "rs232: wrong -2 -2",
    "rs232: hold 0",
    "rs232: second -4",
    "rs232: held 0 0 -9",
    "rs232: after 0",
    "rs232: back 1 !",
    "rs232: done",
]


class Loopback:
    """SIO0/A at 9600 baud whose output is wired to its input."""

    BYTE = 10_416               # T-states of ten bits at 10 MHz

    def __init__(self):
        self.registers = {}
        self.pointer = 0
        self.resets = 0
        self.clock = []         # writes to CTC channel 0
        self.sent = bytearray()
        self.wire = []          # (byte, the T-state it has arrived)
        self.fifo = []
        self.overruns = 0
        self.free = 0           # the shift register is empty from here
        self.early = 0          # bytes written before the buffer was empty

    def advance(self, now):
        while self.wire and self.wire[0][1] <= now:
            byte, _ = self.wire.pop(0)
            if len(self.fifo) == 3:
                self.overruns += 1
                self.fifo.pop()
            self.fifo.append(byte)

    def ready(self, now):
        return now >= self.free - self.BYTE

    def read(self, port, now):
        self.advance(now)
        if port == 0x20:
            return self.fifo.pop(0) if self.fifo else 0xFF
        return 0x28 | (0x04 if self.ready(now) else 0) | bool(self.fifo)

    def write(self, port, value, now):
        self.advance(now)
        if port == 0x20:
            self.early += not self.ready(now)
            self.sent.append(value)
            self.free = max(self.free, now) + self.BYTE
            self.wire.append((value, self.free))
        elif self.pointer:
            self.registers[self.pointer] = value
            self.pointer = 0
        elif value == 0x18:
            self.resets += 1
            self.registers.clear()
        else:
            self.pointer = value & 7


@require(os.path.exists(IMAGE) and os.path.exists(PROGRAM),
         "run make all rs232-image")
class TestRs232(HwtestReplay):
    IMAGE_SUBDIR = "build-rs232"

    def test_the_client_over_a_loopback(self):
        with open(PROGRAM, "rb") as handle:
            program = handle.read()
        port = self.port = Loopback()
        machine = self.start(card=True, extra_files={"RS232.EXE": program})
        start = len(machine.glyphs)
        machine.sio_rx.extend(b"\x1b\x1b\x1b/fs/rs232.exe\r")

        def tick(_step):
            self.pump(machine)
            return "rs232: done" in "".join(machine.glyphs[start:])

        done = self.drive(machine, STEP_LIMIT, set(), lambda _: None,
                          tick=tick, every=0x1FF)
        self.pump(machine)
        text = self.trace(machine, start)
        lines = [line.strip() for line in text.replace("\r", "\n").split("\n")
                 if line.strip().startswith("rs232:")]
        self.assertIsNotNone(done, text[-600:])
        self.assertEqual(lines, LINES)
        self.assertEqual(bytes(port.sent), b"Kona!")
        self.assertEqual((port.overruns, port.early), (0, 0))
        self.assertEqual(port.registers, {4: 0x44, 3: 0xC1, 5: 0xEA, 1: 0})
        self.assertEqual(port.clock, [0x47, 12] * port.resets)

    def request_shell(self, z):
        """The image starts the desktop; Escape at reset gives the shell."""
        z.hid.hid_queue.appendleft(0x1b)

    def boot_to_shell(self, z, *args, **options):
        """Plug the port in before the reset; the CTC is already there."""
        port = self.port
        io_in, io_out = z.io_in, z.io_out

        def read(number):
            if number & 0xFF in (0x20, 0x21):
                return port.read(number & 0xFF, z.tstates)
            return io_in(number)

        def write(number, value):
            if number & 0xFF in (0x20, 0x21):
                port.write(number & 0xFF, value & 0xFF, z.tstates)
                return None
            if number & 0xFF == 0x40 and z.pc >= 0x6000 and value:
                port.clock.append(value & 0xFF)
            return io_out(number, value)

        z.io_in, z.io_out = read, write
        return super().boot_to_shell(z, *args, **options)


if __name__ == "__main__":
    unittest.main()
