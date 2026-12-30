"""Settings and the file browser: a document opens in the program that the
user has chosen for its ending. See widgets.py for the image."""
import unittest

from replay import read_symbols
from tests.test_setting import AT, PAGE, read
from tests.ui import desktop, widgets
from tests.ui.clients import USER, picture

CARD = (486, 28)
DOWN = desktop.DOWN


class Associate(widgets.Widgets):
    def setUp(self):
        self.d = widgets.NewDesktop()
        self.symbols = read_symbols(USER / "window/window.map")
        self.d.start({"WINDOW.EXE": (USER / "window.exe").read_bytes()})
        self.z, self.r, self.e = self.d.z, self.d.r, self.d.event
        self.z.hid.fs2_add("README.TXT", b"Read me\r\n")
        self.z.hid.fs2_add("NOTES.DOC", b"Notes\r\n")
        self.z.hid.fs2_add("PLAIN", b"x")
        self.stack = self.phys(0, 56320)
        self.z.phys[self.stack:self.stack + 900] = b"\xa5" * 900
        self.until(lambda: any(self.used()), 8000)

    def keys(self, *keys, wait=500):
        for key in keys:
            for part in ([key] if key[:1] == b"\x1b" else [bytes([c]) for c in key]):
                self.e(part)
        self.run_ms(wait)

    def shot(self, name):
        picture(self.screen(), "associate-" + name)

    def settings(self):
        return read(bytes(self.z.phys[AT:AT + PAGE]))

    def program(self):
        """Owners of places that are neither the browser nor Settings."""
        return {self.owner(n) for n in range(6) if self.used()[n]}

    def files(self):
        self.gesture(CARD), self.gesture(CARD)
        self.until(lambda: self.windows() == 1, 8000)
        self.run_ms(2500)

    def opened(self, line):
        """Enter on a line starts WINDOW.EXE with the document."""
        before = self.program()
        self.keys(b"\x1b[H", *[DOWN] * line, b"\r")
        self.until(lambda: self.program() - before, 8000)
        self.run_ms(500)
        pid, = self.program() - before
        return self.r.process_bytes(self.z, pid, 21, 1) and pid

    def choose_settings(self):
        """Settings in the cup menu."""
        self.gesture((20, 5))
        self.shot("menu")
        self.gesture((40, 62))

    def test_settings_window(self):
        self.choose_settings()
        self.until(lambda: self.windows() == 1, 8000)
        self.run_ms(1500)
        # Again: the same window, not a second program.
        before = self.program()
        self.choose_settings()
        self.run_ms(3000)
        self.assertEqual((1, before), (self.windows(), self.program()))
        self.shot("empty")
        self.keys(b"\x0e", wait=1000)
        self.shot("ending")
        self.keys(b"txt\r", wait=2500)
        self.shot("choose")
        self.keys(b"\t", b"/fs/APPS/WINDOW.EXE\r", wait=3000)
        self.shot("one")
        self.assertEqual({"open.TXT": "/fs/APPS/WINDOW.EXE"}, self.settings())
        self.check_repaint()
        # A second one goes before it. Then remove the first again.
        self.keys(b"\x0e", wait=1000)
        self.keys(b".doc\r", wait=2500)
        self.keys(b"\t", b"/system/settings.exe\r", wait=3000)
        self.assertEqual({"open.TXT", "open.DOC"}, set(self.settings()))
        self.shot("two")
        self.keys(DOWN, b"\x04", wait=1000)
        self.shot("remove")
        self.keys(b"\r", wait=1500)
        self.assertEqual({"open.DOC"}, set(self.settings()))
        # Programs and wrong endings are refused.
        for wrong in (b"exe\r", b"a b\r"):
            self.keys(b"\x0e", wait=1000)
            self.keys(wrong, wait=1000)
            self.shot("refused")
            self.keys(b"\r", wait=800)
        self.assertEqual({"open.DOC"}, set(self.settings()))
        self.keys(b"\x11", wait=1500)
        self.assertEqual(0, self.windows())

    def test_the_browser_asks_once(self):
        self.files()
        self.keys(b"\x1b[H", *[DOWN] * 3, b"\r", wait=1500)
        self.shot("unknown")
        self.assertEqual({}, self.settings())
        self.keys(b"\r", wait=2500)
        before = self.program()
        self.keys(b"\t", b"/fs/APPS/WINDOW.EXE\r")
        self.until(lambda: self.program() - before, 9000)
        self.run_ms(1500)
        self.assertEqual({"open.TXT": "/fs/APPS/WINDOW.EXE"}, self.settings())
        self.shot("started")
        # The next time it starts at once.
        before = self.program()
        self.keys(b"\r")
        self.until(lambda: self.program() - before, 9000)
        pid, = self.program() - before
        page = self.r.process_bytes(self.z, pid, 21, 1)[0]
        self.assertIn(b"/fs/README.TXT", bytes(self.z.phys[page << 13:(page << 13) + 0x100]))


def load_tests(loader, tests, pattern):
    return unittest.TestSuite(Associate(name) for name in (
        "test_settings_window", "test_the_browser_asks_once"))


if __name__ == "__main__":
    unittest.main()
