"""ZShell below the menu bar of the desktop. See widgets.py for the image.

The program draws the text and the desktop the bar, so most checks compare
the display after both have worked with one where only one had to."""
from pathlib import Path
import subprocess
import unittest

from tests.ui import widgets
from tests.ui.clients import MS

EDITOR = Path(__file__).resolve().parents[2] / "UserSoftware/KonaEdit"
SHELL, CUP, MENU, QUIT, SMOOTH = (40, 52), (20, 5), (60, 5), (60, 17), (60, 27)
PLACE = 0x1FE000 + 0xF40
LINE = 166667 / 262
INK, PAPER = 3, 5


class Terminal(widgets.Widgets):
    @classmethod
    def setUpClass(cls):
        super().setUpClass()
        subprocess.run(["make", "-C", str(EDITOR)], check=True, stdout=subprocess.DEVNULL)

    def setUp(self):
        self.d = widgets.NewDesktop()
        self.d.start({"WINDOW.EXE": b""})
        self.z, self.r, self.e = self.d.z, self.d.r, self.d.event
        # An IOC that reports the mouse. With an older one the desktop asks
        # for it every third tick, also while the bar moves.
        self.z.hid.level = 77
        self.z.hid.mouse_mount()
        self.stack = self.phys(0, 56320)
        self.z.phys[self.stack:self.stack + 900] = b"\xa5" * 900
        self.until(lambda: any(self.used()), 8000)
        self.run_ms(300)
        self.free = self.r.read(self.z, "_kos_page_free")
        self.desktop = self.display()
        self.open()

    def open(self):
        for at in (CUP, SHELL):
            self.gesture(at)
        self.until(lambda: self.place(2), 3000)
        self.settle()

    def gesture(self, *places):
        """Press at the first place, release at the last."""
        d = self.d
        steps = [(places[0], 0), (places[0], 1)] + [(at, 1) for at in places] + [(places[-1], 0)]
        for (x, y), buttons in steps:
            self.z.hid.mouse_event(buttons, x - d.x, y - d.y)
            d.x, d.y = x, y
            self.until(lambda: not self.z.hid.mouse_active, 8000)
            self.run_ms(80)
        self.run_ms(200)

    def place(self, n):
        return self.z.phys[PLACE + n]

    def display(self):
        """The 212 visible lines, without sprites."""
        v = self.z.vdp
        return b"".join(bytes(v.vram[256 * ((y + v.regs[23]) & 255):][:256]) for y in range(212))

    def settle(self, ms=1500):
        last = None
        for _ in range(ms // 100 * 3):
            self.run_ms(100)
            now = self.display()
            if now == last:
                return
            last = now

    def type(self, text):
        self.z.hid.hid_queue.extend(text)
        self.until(lambda: not self.z.hid.hid_queue, 30000)
        self.settle()

    def sprite(self, n):
        """Place on the display, or None if hidden."""
        ram = self.z.vdp.vram
        for i in range(n + 1):
            y, x = ram[0x1F200 + 4 * i:0x1F202 + 4 * i]
            if y == 0xD8:
                return None
        return 2 * x, (y + 1 - self.z.vdp.regs[23]) & 255

    # --- the picture
    def test_scrolling_keeps_the_bar(self):
        self.type(b"help\r" * 6)
        bar = self.display()[:12 * 256]
        self.assertEqual(bar[11 * 256:], bytes([PAPER * 17]) * 256)
        self.assertEqual(self.sprite(0), (self.d.x, self.d.y))
        origins = set()
        for _ in range(14):
            self.type(b"help\r")
            origins.add(self.place(4))
            self.assertEqual(self.display()[:12 * 256], bar)
            self.assertEqual(self.sprite(0), (self.d.x, self.d.y))
            self.assertEqual(self.sprite(1), (self.d.x, self.d.y))
            self.assertEqual(self.sprite(2), (18, 12 + 24 * 8))
        self.assertGreater(len(origins), 5)

    def test_menus_over_every_place(self):
        """The display begins at each of the 32 places once."""
        self.type(b"help\r" * 6)
        for i in range(32):
            clean = self.display()
            self.gesture(CUP)
            self.assertNotEqual(self.display(), clean)
            menu = self.display()[:88 * 256]
            if not i:
                first = b"".join(menu[256 * y + 4:256 * y + 60] for y in range(88))
            self.assertEqual(b"".join(menu[256 * y + 4:256 * y + 60] for y in range(88)), first)
            self.e(b"\x1b", ready="desk_poll")
            self.run_ms(200)
            self.assertEqual(self.display(), clean, self.place(4))
            self.type(b"\r")

    def test_no_flicker(self):
        """Follow the beam: what it shows of the bar is always the bar."""
        bar = self.display()[:12 * 256]
        self.type(b"help\r" * 5)
        for smooth in (1, 0):
            if not smooth:
                self.gesture(MENU, SMOOTH)
                self.run_ms(200)
            self.assertEqual(self.place(7), smooth)
            v, bad = self.z.vdp, set()
            self.z.hid.hid_queue.extend(b"help\r")
            start, end = self.z.tstates, 0
            origin, scrolls = self.place(4), 0
            while self.z.tstates < start + 900 * MS:
                self.z.run(200)
                if self.place(4) != origin:
                    origin, scrolls, end = self.place(4), scrolls + 1, self.z.tstates
                y = int(v.frame_clock / LINE)
                if y < 12:
                    at = 256 * ((y + v.regs[23]) & 255)
                    if v.vram[at:at + 256] != bar[256 * y:256 * y + 256]:
                        bad.add(v.frames)
            print("smooth" if smooth else "at once", scrolls, "lines,",
                  round((end - start) / MS), "ms,", len(bad), "frames with a wrong bar")
            self.assertGreater(scrolls, 4)
            if smooth:
                self.assertFalse(bad)

    def test_scrolling_between_fixed_rows(self):
        """An editor moves the lines between its menu and its status line,
        in both directions."""
        self.z.hid.fs2_add("KEDIT.EXE", (EDITOR / "build/user/kedit.exe").read_bytes())
        bar = self.display()[:12 * 256]
        self.z.hid.hid_queue.extend(b"/fs/kedit.exe\r")
        self.until(lambda: self.display()[13 * 256 + 200:][:8] == bytes([INK * 17]) * 8, 9000)
        self.settle()
        menu = self.display()[12 * 256:20 * 256]
        origins = set()
        for i in range(36):
            self.type(b"line %d\r" % i)
            origins.add(self.place(4))
            self.assertEqual(self.display()[:20 * 256], bar + menu, i)
        for i in range(36):
            self.type(b"\x1b[A")
            origins.add(self.place(4))
            self.assertEqual(self.display()[:20 * 256], bar + menu, i)
        self.assertGreater(len(origins), 9)

    # --- who gets what
    def test_keys_belong_to_the_menu_while_it_is_open(self):
        self.type(b"echo one")
        clean = self.display()
        self.gesture(CUP)
        self.z.hid.hid_queue.extend(widgets.desktop.DOWN)
        self.run_ms(300)
        self.assertEqual(self.place(3), 1)
        self.z.hid.hid_queue.extend(b"\x1b")
        self.run_ms(300)
        self.assertEqual((self.place(3), self.place(1), self.place(0)), (0, 0, 1))
        self.assertEqual(self.display(), clean)
        self.type(b"x")
        self.assertNotEqual(self.display(), clean)

    def test_output_waits_for_the_menu(self):
        self.type(b"help\r" * 6)
        self.z.hid.hid_queue.extend(b"ls /system\r")
        self.run_ms(150)
        self.gesture(MENU)
        shown = self.display()
        self.run_ms(500)
        self.assertEqual(self.display(), shown)
        self.gesture((300, 150))
        self.settle()
        self.assertNotEqual(self.display(), shown)
        self.assertEqual(self.sprite(0), (300, 150))

    def test_pointer_moves_during_output(self):
        self.z.hid.hid_queue.extend(b"help\r" * 6)
        for i in range(12):
            self.gesture((100 + 20 * i, 60 + 9 * i))
            self.assertEqual(self.sprite(0), (100 + 20 * i, 60 + 9 * i))

    # --- the end
    def back(self):
        self.until(lambda: not self.place(2), 3000)
        self.run_ms(1500)
        self.assertEqual(self.display(), self.desktop)
        self.assertEqual(self.r.read(self.z, "_kos_page_free"), self.free)

    def test_exit_and_again(self):
        self.type(b"help\r" * 6)
        self.type(b"exit\r")
        self.back()
        self.open()
        self.gesture(MENU, QUIT)
        self.back()

    def test_quit_during_output(self):
        """The shell ends anywhere, also with the lock. No keys are left for
        the menu: Return there would end the drag."""
        for ms in (3, 21, 37, 50, 64):
            self.type(b"help\r" * 5)
            self.z.hid.hid_queue.extend(b"ls /system\r")
            self.until(lambda: not self.z.hid.hid_queue)
            self.run_ms(ms)
            self.gesture(MENU, QUIT)
            self.back()
            self.open()
        self.type(b"exit\r")
        self.back()


def load_tests(loader, tests, pattern):
    return unittest.TestSuite(Terminal(name) for name in Terminal.__dict__
                              if name.startswith("test_"))


if __name__ == "__main__":
    unittest.main()
