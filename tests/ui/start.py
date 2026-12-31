"""Starting programs from the desktop: from a folder, from Applications and
with arguments. See widgets.py for the image."""
import unittest

from replay import V9958_DISPLAY_OFFSET, read_symbols, v9958_screen
from tests.ui import desktop, files, terminal, widgets

DOWN, HOME = desktop.DOWN, b"\x1b[H"
CARD, CUP, MENU, QUIT = files.CARD, terminal.CUP, terminal.MENU, terminal.QUIT
PROGRAM_QUIT = terminal.PROGRAM_QUIT
APPLICATIONS = (40, 27)
USER = desktop.ROOT / "build/sys/user"


class Start(terminal.Terminal):
    size = files.Files.size
    folders = files.Files.folders

    def setUp(self):
        self.d = widgets.NewDesktop()
        self.map = read_symbols(desktop.ROOT / "build/sys/kfiles/user/files/files.map")
        self.symbols = read_symbols(widgets.USER / "window/window.map")
        hello, menus = ((USER / name).read_bytes() for name in ("hello.exe", "tui_menu.exe"))
        window = (widgets.USER / "window.exe").read_bytes()
        self.d.start({"ASK.TTP": hello, "HELLO.EXE": hello, "MENUS.EXE": menus, "WINDOW.EXE": window})
        self.z, self.r, self.e = self.d.z, self.d.r, self.d.event
        self.z.hid.level = 77
        self.z.hid.mouse_mount()
        self.stack = self.phys(0, 56320)
        self.z.phys[self.stack:self.stack + 900] = b"\xa5" * 900
        self.until(lambda: any(self.used()), 8000)
        self.pid = next(self.owner(n) for n in range(6) if self.used()[n])
        for name, data in (("ARGS.TTP", hello), ("BROKEN.EXE", b"nothing" * 9),
                           ("HELLO.EXE", hello), ("MENUS.EXE", menus),
                           ("OLD.EXE", hello[:6] + b"\0" + hello[7:]), ("WINDOW.EXE", window)):
            self.z.hid.fs2_add(name, data)
        self.run_ms(300)

    def open_card(self):
        self.gesture(CARD), self.gesture(CARD)
        self.until(lambda: self.windows() == 1, 8000)
        self.run_ms(2500)
        self.desktop = self.display()
        self.free = self.r.read(self.z, "_kos_page_free")

    def keys(self, *keys):
        for key in keys:
            self.z.hid.hid_queue.extend(key)
            self.run_ms(250)

    def choose(self, line):
        """Return on a line of the folder. APPS comes first."""
        self.keys(HOME, *[DOWN] * line, b"\r")

    def text(self):
        self.settle()
        v = self.z.vdp
        shift = 12 - V9958_DISPLAY_OFFSET
        rows = v9958_screen(v.vram, (v.regs[23] + shift) & 255)
        return "\n".join("".join(c[0] for c in row).rstrip() for row in rows[:25])

    def below(self):
        self.until(lambda: self.place(2), 8000)
        self.run_ms(1500)

    def again(self):
        """The desktop with the folder as it was, and no memory lost."""
        self.until(lambda: not self.place(2), 3000)
        self.run_ms(3000)
        self.assertEqual(self.folders()[0][0], "/fs")
        self.assertEqual(self.windows(), 1)
        self.assertEqual(self.r.read(self.z, "_kos_page_free"), self.free)

    def test_folder(self):
        self.open_card()
        # A command runs in the shell, and the output and a prompt stay.
        self.choose(3)
        self.below()
        text = self.text()
        self.assertIn("Hello, KonaOS!", text)
        self.assertRegex(text, r"/> \./HELLO\.EXE\n")
        self.assertRegex(text.rstrip(), r"\n/>$")
        self.type(b"echo two\r")
        self.assertRegex(self.text(), r"\ntwo\n")
        self.type(b"./args.ttp four\r")
        self.run_ms(1500)
        self.assertRegex(self.text(), r"KonaOS!\nfour\n")
        self.type(b"exit\r")
        self.again()
        # The same with arguments, which are asked for first.
        self.choose(1)
        self.run_ms(1500)
        self.assertEqual(self.place(2), 0)
        self.assertNotEqual(self.display(), self.desktop)
        self.keys(b"one", b" two", b"\r")
        self.below()
        text = self.text()
        self.assertRegex(text, r"Hello, KonaOS!\none\ntwo\n")
        self.gesture(MENU, QUIT)
        self.again()
        # No answer, no program.
        self.choose(1)
        self.run_ms(1500)
        self.keys(b"\x1b")
        self.run_ms(3000)
        self.assertEqual(self.place(2), 0)
        # A program with a screen of its own.
        self.choose(4)
        self.below()
        self.until(lambda: self.place(33) & 1, 3000)
        self.assertIn("Count: 0", self.text())
        self.gesture(MENU, PROGRAM_QUIT)
        self.again()

    def test_whole_display(self):
        """A program without the mark, then the desktop again."""
        self.open_card()
        self.choose(5)
        self.run_ms(6000)
        self.assertEqual(self.place(2), 0)
        whole = self.display()
        self.assertNotEqual(whole, self.desktop)
        self.keys(b" ")
        self.again()

    def test_no_program(self):
        self.open_card()
        self.choose(2)
        self.run_ms(2500)
        self.assertEqual(self.place(2), 0)
        self.assertNotEqual(self.display(), self.desktop)
        self.keys(b"\r")
        self.again()

    def test_applications(self):
        """Each kind there runs as from the folder."""
        self.desktop = self.display()
        for line, what in ((0, None), (1, "Hello, KonaOS!"), (2, "Count: 0")):
            self.gesture(CUP)
            self.gesture(APPLICATIONS)
            self.gesture((140, 27 + 10 * line))
            if what is None:
                self.run_ms(3000)
                self.assertEqual(self.place(2), 0)
                self.keys(b"three", b"\r")
                what = "Hello, KonaOS!\nthree\n"
            self.below()
            self.assertIn(what, self.text())
            if line == 2:
                self.until(lambda: self.place(33) & 1, 3000)
                self.gesture(MENU, PROGRAM_QUIT)
            else:
                self.assertRegex(self.text().rstrip(), "\n/apps>$")
                self.type(b"exit\r")
            self.until(lambda: not self.place(2), 3000)
            self.run_ms(2500)


def load_tests(loader, tests, pattern):
    return unittest.TestSuite(Start(name) for name in Start.__dict__ if name.startswith("test_"))


if __name__ == "__main__":
    unittest.main()
