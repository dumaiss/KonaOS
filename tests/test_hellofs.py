"""The example file provider, drivers/hellofs, in a shell of its own image.

Boots the image of `make hellofs-image` in the simulator. There is a card in
the model, but no driver for it: everything below /fs comes from the example.
"""

import os
import sys
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
sys.path.insert(0, os.path.join(ROOT, "tests"))

from tests.required import require  # noqa: E402
from test_hwtest_sim import HwtestReplay  # noqa: E402

IMAGE = os.path.join(ROOT, "build-hellofs", "konaos.bin")
HELLO = "Hello from a driver."
ABOUT = "There is no card behind them."


@require(os.path.exists(IMAGE), "run make hellofs-image")
class TestHelloFs(HwtestReplay):
    IMAGE_SUBDIR = "build-hellofs"

    def ask(self, machine, command, seconds=3):
        """Type one command and return what it printed."""
        start = len(machine.glyphs)
        machine.sio_rx.extend(command.encode("ascii") + b"\r")
        for _ in range(seconds * 10):
            self.drive(machine, 200_000)
            self.pump(machine)
            text = self.trace(machine, start)
            if len(text.split("> ")) > 1 and text.rstrip(" ").endswith(">"):
                break
        return text

    def setUp(self):
        super().setUp()
        self.machine = self.start(card=True)
        self.machine.sio_rx.extend(b"\x1b\x1b\x1b")
        self.drive(self.machine, 200_000)

    def test_the_commands_of_the_chapter(self):
        self.assertIn(HELLO, self.ask(self.machine, "cat /fs/HELLO.TXT"))
        self.assertIn(ABOUT, self.ask(self.machine, "cat about.txt"))
        listing = self.ask(self.machine, "ls /fs")
        self.assertIn("HELLO.TXT", listing)
        self.assertIn("ABOUT.TXT", listing)
        for command in ("cat /fs/NONE.TXT", "rm /fs/HELLO.TXT",
                        "mkdir /fs/NEW", "cd /fs/HELLO.TXT"):
            text = self.ask(self.machine, command)
            self.assertNotIn(HELLO, text)
        self.assertIn(HELLO, self.ask(self.machine, "cat /fs/HELLO.TXT"))

    def test_a_closed_file_gives_its_row_back(self):
        for _ in range(6):
            self.assertIn(HELLO, self.ask(self.machine, "cat /fs/HELLO.TXT"))


if __name__ == "__main__":
    unittest.main()
