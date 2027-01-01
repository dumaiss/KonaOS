"""The file browser on the new desktop. See widgets.py for the image."""
import struct
import unittest

from replay import read_symbols
from tests.ui import desktop, widgets
from tests.ui.clients import USER, picture
from tests.ui.widgets import F10

CARD = (486, 28)
DOWN, END = desktop.DOWN, b"\x1b[F"


class Files(widgets.Widgets):
    def setUp(self):
        self.d = widgets.NewDesktop()
        self.data = bytes(range(251)) * 12
        built = desktop.ROOT / "build/sys/kfiles/user"
        self.map = read_symbols(built / "files/files.map")
        self.symbols = read_symbols(USER / "window/window.map")
        self.d.start({"WINDOW.EXE": (USER / "window.exe").read_bytes()})
        self.z, self.r, self.e = self.d.z, self.d.r, self.d.event
        add = self.z.hid.fs2_add
        add("README.TXT", b"Read me\r\n")
        add("B.DAT", self.data)
        add("MUSIC", directory=True)
        add("SUB/X.TXT", b"x")
        self.stack = self.phys(0, 56320)
        self.z.phys[self.stack:self.stack + 900] = b"\xa5" * 900
        self.until(lambda: any(self.used()), 8000)
        self.pid = next(self.owner(n) for n in range(6) if self.used()[n])

    def folders(self):
        """Path, entries, first row that is an entry, selected row."""
        out = []
        for i in range(4):
            at = self.map["_window"] + i * self.size
            raw = bytes(self.z.phys[self.phys(self.pid, at + k)] for k in range(140))
            if raw[0] | raw[1]:
                out.append((raw[2:130].split(b"\0")[0].decode(), raw[130], raw[132],
                            struct.unpack_from("<H", raw, 135)[0]))
        return out

    size = 2 + 128 + 5 + 2 + 2 + 6 + 255

    def keys(self, *keys, wait=400):
        for key in keys:
            self.e(key)
        self.run_ms(wait)

    def test_browse(self):
        self.assertEqual(self.folders(), [])
        self.gesture(CARD), self.gesture(CARD)
        self.until(lambda: self.windows() == 1, 8000)
        self.run_ms(1500)
        self.assertEqual(self.folders(), [("/fs", 5, 0, 0xffff)])
        picture(self.screen(), "files")
        self.check_repaint()
        self.run_ms(300)
        # Folders first. Down into SUB and back up to it.
        self.keys(DOWN, DOWN, DOWN, b"\r", wait=1500)
        self.assertEqual(self.folders(), [("/fs/SUB", 1, 1, 0xffff)])
        self.keys(b"\x7f", wait=1500)
        self.assertEqual(self.folders(), [("/fs", 5, 0, 2)])
        # A second window, then the first folder again.
        self.keys(b"\x0e", wait=2000)
        self.assertEqual([f[0] for f in self.folders()], ["/fs", "/fs/SUB"])
        self.gesture((486, 60)), self.gesture((486, 60))
        self.until(lambda: self.windows() == 3, 8000)
        self.run_ms(3000)
        picture(self.screen(), "files3")
        self.assertEqual(self.folders()[2][0], "/system")
        self.check_repaint()
        for _ in range(3):
            self.keys(b"\x17", wait=600)
        self.assertEqual(self.folders(), [])
        self.assertEqual(self.windows(), 0)

    def test_work(self):
        self.gesture(CARD), self.gesture(CARD)
        self.until(lambda: self.windows() == 1, 8000)
        self.run_ms(1500)
        card = self.z.hid.fs2_files
        # Delete the last one.
        self.keys(END, b"\x04", wait=1000)
        picture(self.screen(), "files-delete")
        self.keys(b"\r", wait=1500)
        self.assertNotIn(("README.TXT",), card)
        self.assertEqual(self.folders()[0][1], 4)
        # Rename B.DAT, the sixth line of File.
        self.keys(END, F10, b"\x1b[C", *[DOWN] * 5, b"\r", wait=1000)
        picture(self.screen(), "files-rename")
        self.keys(*[bytes([c]) for c in b"c.dat"], b"\r", wait=1500)
        self.assertEqual(bytes(card[("C.DAT",)]), self.data)
        self.assertEqual(self.folders()[0][3], 3)
        # Copy it, once to a new name and once over an old one.
        self.keys(b"\x03", wait=1000)
        self.keys(*[bytes([c]) for c in b"/fs/sub/d.dat"], b"\r", wait=6000)
        self.assertEqual(bytes(card[("SUB", "D.DAT")]), self.data)
        self.keys(b"\x03", wait=1000)
        self.keys(*[bytes([c]) for c in b"/fs/SUB/X.TXT"], b"\r", wait=2000)
        picture(self.screen(), "files-refused")
        self.assertEqual(bytes(card[("SUB", "X.TXT")]), b"x")
        self.keys(b"\r")
        # A new folder.
        self.keys(F10, b"\x1b[C", *[DOWN] * 4, b"\r", wait=1000)
        self.keys(b"N", b"E", b"W", b"\r", wait=1500)
        self.assertIn(("NEW",), self.z.hid.fs2_dirs)
        self.assertEqual(self.folders()[0][3], 2)
        # Start a program from its folder.
        before = sum(map(bool, self.used()))
        self.keys(b"\x1b[H", b"\r", wait=1500)
        self.keys(DOWN, DOWN, b"\r")
        self.until(lambda: sum(map(bool, self.used())) == before + 1, 8000)
        self.run_ms(1500)
        self.assertEqual(self.folders()[0][0], "/fs/APPS")
        self.check_repaint()


def load_tests(loader, tests, pattern):
    return unittest.TestSuite(Files(name) for name in ("test_browse", "test_work"))


if __name__ == "__main__":
    unittest.main()
