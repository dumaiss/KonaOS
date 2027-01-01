"""Ending programs from the desktop, and the way back when the desktop itself
fails. See widgets.py for the image."""
import unittest

from tests.ui import desktop, widgets
from tests.ui.clients import MS, OK, picture
from tests.ui.widgets import F10

DOWN, UP, RIGHT, LEFT = desktop.DOWN, b"\x1b[A", b"\x1b[C", b"\x1b[D"
STOP_LINE, FIRST = (40, 71), (160, 71)
CANCEL, STOP = (200, 123), (312, 123)
BUSY = -4


class Stopping(widgets.Widgets):
    def tearDown(self):
        if self.d.root() == 0:
            super().tearDown()

    def alive(self):
        return [p for p in range(32) if self.state(p)]

    def free(self):
        return self.r.read(self.z, "_kos_page_free")

    def program(self, how):
        """One program with a window, which hangs in one of two ways."""
        self.until(lambda: any(self.used()), 8000)
        self.run_ms(500)
        self.before = self.free()
        p = self.begin()
        self.assertEqual(self.do(p, "c", 1, 60, 90, 300, 90, text=b"Letter"), OK)
        self.do(p, "t", 1, text=b"Letter")
        self.do(p, "s", 1)
        if how:
            self.poke(p, "go", how)
            self.run_ms(200)
        return p

    # --- Stop from the menu
    def test_stop_with_the_keyboard(self):
        p = self.program(b"h")
        clean = self.screen()
        for key in [F10] + [DOWN] * 5 + [RIGHT]:
            self.e(key)
        self.run_ms(300)
        picture(self.screen(), "stop-menu")
        self.e(b"\r")
        self.run_ms(300)
        picture(self.screen(), "stop-question")
        # Enter means Cancel until another button is chosen.
        self.e(b"\r")
        self.run_ms(300)
        self.assertEqual((self.screen(), self.state(p) != 0), (clean, True))
        for key in [F10] + [UP] * 2 + [b"\r", b"\r", RIGHT, LEFT, b"\t", b"\r"]:
            self.e(key)
        self.until(lambda: not self.state(p), 1000)
        self.run_ms(500)
        self.assertEqual((self.windows(), len(self.alive())), (0, 2))
        self.assertEqual(self.free(), self.before)
        self.check_repaint()
        self.assertEqual(self.program(None), p)

    def test_stop_with_the_mouse(self):
        p = self.program(b"z")
        clean = self.screen()
        def ask():
            for at in ((20, 5), STOP_LINE, FIRST):
                self.gesture(at)
        for no in (CANCEL, b"\x1b"):
            ask()
            if isinstance(no, bytes):
                self.e(no)
            else:
                # Leaving a button before the release does nothing.
                self.gesture(STOP, (312, 90))
                self.gesture(STOP, CANCEL)
                self.assertNotEqual(self.screen(), clean)
                self.gesture(no)
            self.run_ms(300)
            self.assertEqual((self.screen(), self.state(p) != 0), (clean, True))
        ask()
        self.gesture(STOP)
        self.until(lambda: not self.state(p), 1000)
        self.run_ms(500)
        self.assertEqual((self.windows(), self.free()), (0, self.before))

    def test_program_that_runs_into_a_closed_zone(self):
        """KonaOS ends it, its windows go and the desktop stays."""
        p = self.program(b"j")
        self.until(lambda: not self.state(p), 1000)
        self.run_ms(500)
        self.assertEqual((self.windows(), self.free()), (0, self.before))
        self.check_repaint()

    def test_program_without_a_window(self):
        """Also the file browser is in the list, and starts again by itself."""
        p = self.begin()
        clean = self.screen()
        browser = next(q for q in self.alive() if q not in (0, p))
        for at in ((20, 5), STOP_LINE):
            self.gesture(at)
        picture(self.screen(), "stop-list")
        self.gesture(FIRST)
        self.gesture(STOP)
        self.until(lambda: not self.state(p), 1000)
        for at in ((20, 5), STOP_LINE, FIRST):
            self.gesture(at)
        self.gesture(STOP)
        self.until(lambda: not self.state(browser), 1000)
        self.run_ms(300)
        self.assertEqual(self.alive(), [0])
        # An empty list has nothing to choose, and the menu goes.
        for at in ((20, 5), STOP_LINE, FIRST):
            self.gesture(at)
        self.run_ms(300)
        self.assertEqual(self.screen(), clean)
        self.gesture((486, 28)), self.gesture((486, 28))
        self.until(lambda: self.windows() == 1, 8000)

    # --- the desktop itself
    def crash(self):
        """KView returns to its start address, the least harmful of all crashes.
        One that writes into common memory takes the kernel with it."""
        z = self.z
        self.e(b"m")
        z.sp = int.from_bytes(self.r.process_bytes(z, 0, 242, 2), "little") - 2
        z.pc = next(a for a in range(0x200, 0x7000) if z.rd(a) == 0xC9)
        start = z.tstates
        self.until(lambda: not self.state(0), 1000)
        return start

    def back(self, start):
        """Milliseconds until the shell runs, alone and usable."""
        z = self.z
        self.until(lambda: b"kview.exe exit" in bytes(z.sio_tx), 8000)
        spent = (z.tstates - start) / MS
        self.r.run_to(z, "/> ")
        self.assertIn(b"boot: /system/kview.exe exit 12\r\n", bytes(z.sio_tx))
        self.assertEqual(len(self.alive()), 1)
        since = len(z.glyphs)
        z.hid.hid_queue.extend(b"echo owned\r")
        self.r.run_to(z, "owned\n/> ", since=since)
        picture(self.screen(), "back")
        z.hid.hid_queue.extend(b"desktop\r")
        self.d.x, self.d.y = 256, 106
        self.d.reach("desk_wait")
        self.until(lambda: any(self.used()), 8000)
        self.run_ms(500)
        self.assertEqual(self.free(), self.before)
        print("The shell after", round(spent), "ms")
        return spent

    def test_crash_beside_a_busy_program(self):
        self.program(b"h")
        self.assertTrue(4900 < self.back(self.crash()) < 5600)

    def test_crash_beside_a_sleeping_program(self):
        self.program(b"z")
        self.assertTrue(4900 < self.back(self.crash()) < 5600)

    def test_programs_that_end_themselves(self):
        """Then a program is stopped on the second desktop, whose programs
        can also have process slot zero."""
        self.program(None)
        self.assertLess(self.back(self.crash()), 1000)
        self.assertNotEqual(self.d.root(), 0)
        for _ in range(2):
            for at in ((20, 5), (40, 27), (140, 27)):
                self.gesture(at)
            self.run_ms(3000)
        self.assertEqual((len(self.alive()), sum(map(bool, self.used()))), (4, 3))
        self.assertIn(0, self.alive())
        for left in (3, 2, 1):
            for at in ((20, 5), STOP_LINE, FIRST):
                self.gesture(at)
            self.gesture(STOP)
            self.run_ms(500)
            self.assertEqual(len(self.alive()), left)

    def test_time_to_save(self):
        """Three seconds of work are allowed, starting programs is not."""
        p = self.program(None)
        self.poke(p, "late", (469).to_bytes(2, "little"))
        start = self.crash()
        self.run_ms(500)
        self.assertEqual(self.alive(), [p])
        self.assertEqual(self.peek(p, "status", 2) - 65536, BUSY)
        self.assertTrue(2900 < self.back(start) < 3500)

    def test_too_slow_to_save(self):
        p = self.program(None)
        self.poke(p, "late", (3000).to_bytes(2, "little"))
        self.assertTrue(4900 < self.back(self.crash()) < 5600)


def load_tests(loader, tests, pattern):
    return unittest.TestSuite(Stopping(name) for name in Stopping.__dict__
                              if name.startswith("test_"))


if __name__ == "__main__":
    unittest.main()
