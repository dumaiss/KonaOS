"""The Applications menu: an APP appears with its name, other files with that of
the file, in the order of what is shown."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from tests.ui import clients, desktop, start, terminal, widgets

ROW = 14 + 33


class Programs(start.Start):
    def setUp(self):
        hello = (start.USER / "hello.exe").read_bytes()
        files = {"ZED.APP": self.app(hello, "A program"), "HELLO.EXE": hello,
                 "FULL.APP": self.app(hello, "M" * 32), "BAD.APP": b"nothing" * 90,
                 "NONAME.APP": self.app(hello, "\x00"), "SHORT.APP": b"KAPP\1"}
        self.d = widgets.NewDesktop()
        self.d.start(files)
        self.z, self.r, self.e = self.d.z, self.d.r, self.d.event
        self.z.hid.level = 77
        self.z.hid.mouse_mount()
        self.stack = self.phys(0, 56320)
        self.z.phys[self.stack:self.stack + 900] = b"\xa5" * 900
        self.until(lambda: any(self.used()), 8000)
        self.run_ms(1000)

    def app(self, exe, name):
        """A name of one zero is written into the file afterwards."""
        root = desktop.ROOT
        with tempfile.TemporaryDirectory() as folder:
            folder = Path(folder)
            (folder / "in.exe").write_bytes(exe)
            subprocess.run([sys.executable, str(root / "tools/apppack.py"), str(folder / "in.exe"),
                            str(folder / "out.app"), "--name", name.strip("\0") or "x", "--type", "cli",
                            "--kres", str(root / "build/sys/host/kres")],
                           check=True, stdout=subprocess.DEVNULL)
            data = bytearray((folder / "out.app").read_bytes())
        if name == "\0":
            data[520] = 0
        return bytes(data)

    def listed(self):
        at = self.phys(0, self.d.symbols["_program"])
        rows = [bytes(self.z.phys[at + i * ROW:at + (i + 1) * ROW]) for i in range(6)]
        return [(r[:14].split(b"\0")[0], r[14:].split(b"\0")[0]) for r in rows]

    def test_names(self):
        self.assertEqual(self.listed(), [
            (b"ZED.APP", b"A program"), (b"BAD.APP", b"BAD.APP"), (b"HELLO.EXE", b"HELLO.EXE"),
            (b"FULL.APP", b"M" * 32), (b"NONAME.APP", b"NONAME.APP"), (b"SHORT.APP", b"SHORT.APP")])
        self.gesture(terminal.CUP)
        self.gesture(start.APPLICATIONS)
        clients.picture(self.z.vdp.vram, "programs")
        # The line starts the file that it stands for.
        self.gesture((140, 27))
        self.below()
        self.assertRegex(self.text(), r"ZED\.APP\n(.*\n)*Hello, KonaOS!")
        self.type(b"exit\r")
        self.until(lambda: not self.place(2), 3000)
        self.run_ms(3000)
        self.assertEqual(self.listed()[0], (b"ZED.APP", b"A program"))


def load_tests(loader, tests, pattern):
    return unittest.TestSuite([Programs("test_names")])


if __name__ == "__main__":
    unittest.main()
