#!/usr/bin/env python3
"""Driver handler acceptance replay.

Boots build-drv-selftest/konaos-drv-selftest.bin (systems/drv.json: SIO,
IOC, HID, V9958, timer, sound and JOY, with SERIAL standard I/O) with the
client tests/ns/drv.c as /system/drv.exe.  The client calls each converted
driver handler with raw RST 20h channel calls and checks the result, the
reply words and that carry is clear; this replay supplies the peers its
expectations name and checks what only the peers can see:

* the controller latches hold 5Ah and A5h, which JOY's READ returns in
  reply E for pads 0 and 1;
* the IOC peer queues the keyboard bytes "kbd" and one mouse report, which
  HID fetches through IOC's command lane and reads from IOC's staged reply
  frame;
* the sound peer records every port write: the init silence, the client's
  two {target, value} pairs (PSG0 90h, DAC 55h), then the RESET operation's
  silence, the exclusive bind's ACQUIRE silence and the unbind's RELEASE
  (DE = 1) silence;
* the client's verdict line reports every check, and the launcher reports
  a zero exit status.

The named build artifacts are required prerequisites (`make drv-image`).
"""

import os
import re
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(ROOT, "tools"))

from replay import STEP_LIMIT, Replay  # noqa: E402
from z80sim import IocCommandPeer, SoundPeer  # noqa: E402

IMAGE_SUBDIR = "build-drv-selftest"
IMAGE_NAME = "konaos-drv-selftest.bin"

EXIT_LINE = b"boot: /system/drv.exe exit 0\r\n"
SELFTEST_OK = "drv selftest: OK\r\n"

# The peers' inputs, which the client's checks expect.
LATCHES = [0x5A, 0xA5]
KEYBOARD = b"kbd"
MOUSE_REPORT = (3, 1, 1, 5, -3, 1)   # flags, buttons, pressed, dx, dy, wheel

# The client's lines, in order.
TRANSCRIPT = [
    "drv: probe\r\n",
    "drv: joy 005A 00A5 info FC02 00FF\r\n",
    "drv: timer info F5E1 00FA\r\n",
    "drv: sound info 0004 00E4\r\n",
    "drv: sound written\r\n",
    "drv: sound released\r\n",
    "drv: hid text 3\r\n",
    "drv: hid mouse FD05\r\n",
    "drv: video hardware only\r\n",
    "drv: video hold released\r\n",
]


class DrvSelftestReplay(Replay, unittest.TestCase):
    IMAGE_SUBDIR = IMAGE_SUBDIR
    IMAGE_NAME = IMAGE_NAME

    def setUp(self):
        self.load_image()

    def boot(self, limit=STEP_LIMIT):
        """Boot with every peer attached until the launcher reports the
        client's exit status (the verdict line arrives before it)."""
        z = self.make_cpu()
        peer = IocCommandPeer(hid_bytes=KEYBOARD, mouse_reports=[MOUSE_REPORT])
        z.hid = peer
        z.ioc_peer = peer
        z.peer = peer
        z.sound_peer = SoundPeer()
        z.controller_latch.latch = list(LATCHES)
        self.start_kernel(z)
        self.run_until(z, stops=[EXIT_LINE], limit=limit)
        return z

    def test_every_driver_answers_its_register_form(self):
        z = self.boot()
        sio = z.sio_tx.decode("ascii", "replace")

        position = 0
        for line in TRANSCRIPT:
            found = sio.find(line, position)
            self.assertGreaterEqual(found, 0,
                                    "missing or out of order: %r in\n%s"
                                    % (line, sio))
            position = found + len(line)
        self.assertIn(SELFTEST_OK, sio)
        self.assertNotIn("FAIL", sio)
        self.assertNotIn("PANIC", sio)
        match = re.search(r"drv: (\d+)/(\d+) checks\r\n", sio)
        self.assertIsNotNone(match, sio)
        self.assertEqual(match.group(1), match.group(2))
        self.assertGreaterEqual(int(match.group(2)), 50)

        # JOY read each latch once per READ (pad 0 at FCh, pad 1 at FFh).
        self.assertIn(0xFC, z.controller_latch.reads)
        self.assertIn(0xFF, z.controller_latch.reads)
        # HID reached the controller through IOC: the keyboard fetch and the
        # one mouse command, whose report the client checked byte by byte.
        peer = z.ioc_peer
        self.assertTrue(peer.hid_requests)
        self.assertEqual(peer.hid_delivered, len(KEYBOARD))
        self.assertEqual(peer.mouse_commands, 1)

        # Sound: init silence, the two pairs, then three resets (RESET,
        # ACQUIRE, RELEASE with DE = 1), nothing else.
        silence = SoundPeer().silence()
        writes = [(port, value) for port, value, _ in z.sound_peer.writes]
        self.assertEqual(writes, silence + [(0xE0, 0x90), (0xE4, 0x55)] +
                         silence * 3)


if __name__ == "__main__":
    unittest.main()
