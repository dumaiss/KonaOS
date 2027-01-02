"""The shell below the menu bar of the desktop. See widgets.py for the image.

The program draws the text and the desktop the bar, so most checks compare
the display after both have worked with one where only one had to."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from tests.ui import widgets
from tests.ui.clients import MS

ROOT = Path(__file__).resolve().parents[2]
EDITOR = ROOT / "UserSoftware/KonaEdit"
SHEET = ROOT / "UserSoftware/SC2"
PICTURE = ROOT / "UserSoftware/GfxDemo"
SHELL, CUP, MENU = (40, 52), (20, 5), (60, 5)
PASTE, QUIT = (60, 17), (60, 27)
PROGRAM_QUIT = (60, 17)
PLACE = 0x1FE000 + 0xF40
AWAY, BEGUN = 32, 49
LINE = 166667 / 262
INK, PAPER = 3, 5


class Terminal(widgets.Widgets):
    @classmethod
    def setUpClass(cls):
        super().setUpClass()
        for program in (EDITOR, SHEET, PICTURE):
            subprocess.run(["make", "-C", str(program)], check=True, stdout=subprocess.DEVNULL)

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

    def tearDown(self):
        if self.stack is not None:
            super().tearDown()

    def open(self):
        for at in (CUP, SHELL):
            self.gesture(at)
        self.until(lambda: self.place(2), 3000)
        self.until(lambda: self.place(BEGUN), 3000)
        self.run_ms(300)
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
        """Follow the beam: what it shows of the bar is the bar. If the desktop
        gets its turn between the copy of the bar and the move of the display,
        a frame shows four lines of both. This depends on the moment."""
        bar = self.display()[:12 * 256]
        self.type(b"help\r" * 5)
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
        print(scrolls, "lines,",
              round((end - start) / MS), "ms,", len(bad), "frames with a wrong bar")
        self.assertGreater(scrolls, 4)
        self.assertLess(len(bad), 3)

    def edit(self):
        self.add("KEDIT.EXE", "UserSoftware/KonaEdit/build/user/kedit.exe")
        self.start(b"/fs/kedit.exe", False)
        self.ready()

    def ready(self):
        """A program has its menus in the bar."""
        self.until(lambda: self.place(33) & 1, 3000)
        self.run_ms(300)
        self.settle()

    def test_scrolling_above_a_status_line(self):
        """An editor moves the lines above its last row in both directions.
        The beam never meets another row there."""
        self.edit()
        bar = self.display()[:12 * 256]
        for i in range(26):
            self.type(b"line %d\r" % i)
        self.assertEqual(self.display()[:12 * 256], bar)
        status = self.display()[204 * 256:]
        v, origins = self.z.vdp, set()
        for key in (b"\r", b"\x1b[A"):
            bad, origin, scrolls = set(), self.place(4), 0
            for _ in range(30):
                self.z.hid.hid_queue.extend(key)
                end = self.z.tstates + 160 * MS
                while self.z.tstates < end:
                    self.z.run(200)
                    if self.place(4) != origin:
                        origin, scrolls = self.place(4), scrolls + 1
                        origins.add(origin)
                    y = int(v.frame_clock / LINE)
                    if 204 <= y < 212:
                        at = 256 * ((y + v.regs[23]) & 255) + 160
                        if v.vram[at:at + 90] != status[256 * (y - 204) + 160:][:90]:
                            bad.add(v.frames)
            print("status line:", scrolls, "lines,", len(bad), "frames with a wrong one")
            self.assertGreater(scrolls, 4)
            self.assertEqual(self.display()[:12 * 256], bar)
            self.assertFalse(bad)
        self.assertGreater(len(origins), 9)

    # --- menus of a program
    COUNT, WORDS = (100, 5), (150, 5)

    def words(self, row):
        """The dark pixels of a text row, to compare it."""
        return self.display()[(12 + 8 * row) * 256:][:8 * 256]

    def menus(self):
        self.add("MENUS.EXE", "build/sys/user/tui_menu.exe")
        self.shell = self.display()[:12 * 256]
        self.start(b"/fs/menus.exe", False)
        self.ready()
        self.assertNotEqual(self.display()[:12 * 256], self.shell)

    def test_menus_of_a_program(self):
        self.menus()
        zero = self.words(3)
        clean = self.display()
        # Gray: only the menu closes there.
        self.gesture(self.COUNT, (100, 27))
        self.settle()
        self.assertEqual(self.words(3), zero)
        self.assertEqual(self.display(), clean)
        self.gesture(self.COUNT, (100, 17))
        self.settle()
        one = self.words(3)
        self.assertNotEqual(one, zero)
        # With the keys. F10 begins at the first menu of the program.
        self.z.hid.hid_queue.extend(b"\x1b[21~")
        self.until(lambda: self.place(3), 500)
        self.run_ms(200)
        for key in (widgets.desktop.DOWN, b"\r"):
            self.z.hid.hid_queue.extend(key)
            self.run_ms(300)
        self.settle()
        self.assertEqual(self.words(3), zero)
        self.type(b"\x01")
        self.assertEqual(self.words(3), one)
        # Its Quit is the one below its name.
        self.gesture(MENU, PROGRAM_QUIT)
        self.settle()
        self.assertEqual(self.display()[:12 * 256], self.shell)
        self.assertEqual((self.place(2), self.place(33)), (1, 0))
        self.type(b"exit\r")
        self.back()

    def test_a_program_that_does_not_answer(self):
        self.menus()
        clean = self.display()
        for stop in (0, 1):
            self.gesture(self.COUNT, (100, 41))
            self.run_ms(300)
            self.gesture(self.COUNT, (100, 17))
            self.run_ms(2000)
            self.assertEqual(self.place(3), 0)
            self.until(lambda: self.place(3), 2500)
            self.run_ms(300)
            self.assertNotEqual(self.display(), clean)
            self.z.hid.hid_queue.extend(b"\x1b[C\r" if stop else b"\x1b")
            self.run_ms(500)
            if not stop:
                self.assertEqual(self.place(3), 0)
                # It goes on, and what was chosen is not lost.
                self.run_ms(3000)
                if self.place(3):
                    self.z.hid.hid_queue.extend(b"\x1b")
                self.run_ms(9000)
                self.settle()
                self.assertNotEqual(self.display(), clean)
                self.assertEqual(self.place(3), 0)
        self.settle()
        self.assertEqual(self.display()[:12 * 256], self.shell)
        self.type(b"exit\r")
        self.back()

    def test_editor(self):
        """Mouse, dialogs and Quit."""
        self.edit()
        self.type(b"hello there\rsecond line")
        self.gesture((30, 16))
        self.type(b"X")
        self.gesture((6, 16), (60, 24))
        marked = self.words(0)
        self.type(b"\x03\x1b[F")
        self.type(b"\x1b")
        self.assertNotEqual(self.words(0), marked)
        # Its question keeps the menus off.
        self.gesture(MENU, PROGRAM_QUIT)
        self.settle()
        question = self.display()
        self.gesture((117, 5), (117, 17))
        self.assertEqual(self.display(), question)
        self.type(b"\x1b[C\r")
        self.until(lambda: not self.place(33), 3000)
        self.settle()
        self.type(b"exit\r")
        self.back()

    def test_a_desktop_from_the_prompt(self):
        """The shell below it holds the page of its session."""
        self.type(b"exit\r")
        self.back()
        self.gesture(CUP)
        # Other programs get its stack page when this desktop has ended.
        self.tearDown()
        self.stack = None
        self.gesture((60, 80))
        self.run_ms(4000)
        self.z.hid.hid_queue.extend(b"/system/kview.exe\r")
        self.run_ms(8000)
        self.d.x, self.d.y = 256, 106
        self.open()
        bar = self.display()[:12 * 256]
        self.type(b"help\r" * 5)
        self.assertEqual(self.display()[:12 * 256], bar)
        self.menus()

    # --- copy and paste
    def clip(self):
        """What the clipboard holds."""
        at = self.z.phys.find(b"KC01")
        while at % 8192:
            at = self.z.phys.find(b"KC01", at + 1)
            self.assertGreaterEqual(at, 0)
        n = self.z.phys[at + 4] | self.z.phys[at + 5] << 8
        return bytes(self.z.phys[at + 16:at + 16 + n])

    def drag(self, start, end):
        """Between two (column, row), at the left edges of the characters."""
        self.gesture(*[(max(6 * col, 1), 15 + 8 * row) for col, row in (start, end)])
        self.until(lambda: not self.place(3), 3000)
        self.settle()

    def rows(self):
        """All text, by copying it."""
        self.drag((0, 0), (85, 24))
        return self.clip().split(b"\n")

    def right(self):
        for buttons in (2, 0):
            self.z.hid.mouse_event(buttons, 0, 0)
            self.run_ms(100)

    def test_copy(self):
        """KView reads the letters from the display."""
        letters = bytes(c for c in range(33, 127) if c not in b'"\'\\')
        self.type(b"echo one two three\recho " + letters[1:60] + b"\recho " + letters[60:] + b"\r")
        clean = self.display()
        rows = self.rows()
        self.assertEqual(self.display(), clean)
        at = rows.index(b"one two three")
        self.assertTrue(rows[at - 1].endswith(b"echo one two three"), rows)
        # Forwards, backwards, and over a line end.
        self.drag((4, at), (7, at))
        self.assertEqual(self.clip(), b"two")
        self.drag((13, at), (8, at))
        self.assertEqual(self.clip(), b"three")
        self.drag((8, at), (0, at + 1))
        self.assertEqual(self.clip(), b"three")
        self.drag((8, at), (2, at + 1))
        self.assertEqual(self.clip(), b"three\n" + rows[at + 1][:2])
        # A click copies nothing, and Escape ends a selection.
        self.drag((4, at), (4, at))
        self.assertEqual(self.clip(), b"three\n" + rows[at + 1][:2])
        d = self.d
        for x, buttons in ((1, 0), (1, 1), (40, 1)):
            self.z.hid.mouse_event(buttons, x - d.x, 15 + 8 * at - d.y)
            d.x, d.y = x, 15 + 8 * at
            self.run_ms(150)
        self.assertNotEqual(self.display(), clean)
        self.assertEqual(self.place(3), 1)
        self.z.hid.hid_queue.extend(b"\x1b")
        self.run_ms(300)
        self.assertEqual((self.display(), self.place(3)), (clean, 0))
        self.z.hid.mouse_event(0, 0, 0)
        self.run_ms(200)
        self.assertEqual(self.clip(), b"three\n" + rows[at + 1][:2])
        # The same after the display has moved.
        self.type(b"help\r" * 5 + b"echo " + letters[:40] + b"\r")
        self.assertIn(letters[:40], self.rows())
        self.type(b"exit\r")
        self.back()

    def test_paste(self):
        self.type(b"echo first second\r")
        rows = self.rows()
        at = rows.index(b"first second")
        self.drag((6, at), (12, at))
        self.type(b"echo ")
        self.right()
        self.settle()
        self.type(b"\r")
        self.assertIn(b"second", self.rows())
        # With the menu, and more than fits into the driver at once. Enter
        # comes with each line.
        self.type(b"cls\r")
        text = b"echo a longer line with thirty and more characters 1\recho and one more 2\r"
        self.type(text)
        rows = self.rows()
        first = next(i for i, row in enumerate(rows) if b"thirty" in row)
        col = rows[first].index(b"echo")
        self.drag((col, first), (85, first))
        self.assertEqual(self.clip(), text.split(b"\r")[0])
        self.drag((0, first + 1), (0, first + 2))
        self.drag((0, first + 1), (3, first + 2))
        copied = self.clip()
        self.assertIn(b"\n", copied)
        self.gesture(MENU, PASTE)
        self.settle(4000)
        after = self.rows()
        self.assertTrue(any(row.endswith(copied.split(b"\n")[0]) and row not in rows for row in after), after)
        self.type(b"\rexit\r")
        self.back()

    def test_copy_into_the_editor(self):
        self.type(b"echo from the prompt\r")
        at = self.rows().index(b"from the prompt")
        self.drag((0, at), (15, at))
        self.edit()
        self.type(b"\x16\r\x16")
        first = self.display()[12 * 256:20 * 256]
        self.assertNotEqual(first, bytes([PAPER * 17]) * 2048)
        self.type(b"!\x01\x03")
        self.assertEqual(self.clip(), b"from the prompt\nfrom the prompt!")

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

    # --- programs from the prompt
    def add(self, name, path, text=None):
        """Put a program on the card, with another mark if text is given."""
        exe = bytearray((ROOT / path).read_bytes())
        if text is not None:
            exe[6] = text
        self.z.hid.fs2_add(name, bytes(exe))

    def start(self, command, full):
        self.z.hid.hid_queue.extend(command + b"\r")
        if full:
            self.until(lambda: self.place(AWAY) and not self.place(2), 3000)
        self.until(lambda: not self.z.hid.hid_queue, 9000)
        self.run_ms(1500)
        self.settle()
        self.assertEqual((self.place(2), self.place(AWAY)), (0, 1) if full else (1, 0))

    def key(self, keys=b" "):
        """The key that ends a program on the whole display."""
        self.z.hid.hid_queue.extend(keys)
        self.until(lambda: self.place(2), 3000)
        self.run_ms(500)
        self.settle()

    def alive(self):
        """Pointer, menus and scrolling work."""
        clean = self.display()
        self.gesture(CUP)
        self.assertEqual(self.sprite(0), CUP)
        self.assertNotEqual(self.display(), clean)
        self.e(b"\x1b", ready="desk_poll")
        self.run_ms(200)
        self.assertEqual(self.display(), clean)
        self.type(b"help\r" * 5)
        self.assertEqual(self.display()[:12 * 256], self.bar)

    def returned(self, before):
        """The text from before is there, with the command below it. It moves
        up if the command was in the last row. The logo loses its second
        shade."""
        shade = bytes((3 if b >> 4 == 2 else b >> 4) << 4 | (3 if b & 15 == 2 else b & 15)
                      for b in range(256))
        text, now = (d[12 * 256:].translate(shade) for d in (before, self.display()))
        rows = [n for n in range(3) if text[n * 2048:16 * 2048] == now[:(16 - n) * 2048]]
        self.assertTrue(rows)
        self.assertEqual(self.place(48), 1)

    def test_full_display_and_back(self):
        self.bar = self.display()[:12 * 256]
        self.run_ms(1500)
        self.type(b"/fs/absent.exe\r")
        self.type(b"help\r" * 2)
        before = self.display()
        # Pictures.
        self.add("PICTURE.EXE", "UserSoftware/GfxDemo/build/user/gfxdemo.exe")
        self.start(b"/fs/picture.exe", True)
        self.key()
        self.returned(before)
        self.alive()
        before = self.display()
        # Without the mark, as from an older SDK. It leaves text to read.
        self.add("OLD.EXE", "build/sys/user/hello.exe", 0)
        self.start(b"/fs/old.exe", True)
        self.run_ms(1000)
        self.assertEqual(self.place(2), 0)
        self.key()
        self.returned(before)
        self.add("HELLO.EXE", "build/sys/user/hello.exe")
        self.start(b"/fs/hello.exe", False)
        self.start(b"exclusive /fs/hello.exe", True)
        self.key()
        self.alive()
        self.type(b"exit\r")
        self.back()

    def test_full_display_without_memory(self):
        """The text is gone then, and all else is as usual."""
        self.bar = self.display()[:12 * 256]
        self.add("OLD.EXE", "build/sys/user/hello.exe", 0)
        self.z.hid.hid_queue.extend(b"/fs/old.exe\r")
        self.until(lambda: self.place(AWAY), 3000)
        at = self.r.nucleus_address(self.r.syms["_kos_page_free"])
        free = self.r.read(self.z, "_kos_page_free")
        self.assertEqual(self.z.phys[at], free)
        self.z.phys[at] = 1
        self.until(lambda: not self.place(2), 3000)
        self.z.phys[at] += free - 1
        self.run_ms(1500)
        self.key()
        self.assertEqual(self.place(48), 0)
        self.assertEqual(self.display()[20 * 256:], bytes([PAPER * 17]) * 256 * 192)
        self.alive()
        self.type(b"exit\r")
        self.back()

    def test_containers(self):
        """The mark of the program inside counts."""
        exe = (ROOT / "build/sys/user/hello.exe").read_bytes()
        with tempfile.TemporaryDirectory() as folder:
            for name, mark in (("NEW", 1), ("OLD", 0)):
                source, app = Path(folder) / "HELLO.EXE", Path(folder) / "HELLO.APP"
                source.write_bytes(exe[:6] + bytes([mark]) + exe[7:])
                subprocess.run([sys.executable, str(ROOT / "tools/apppack.py"), str(source), str(app),
                                "--name", "Hello", "--version", "1.0", "--author", "KonaOS",
                                "--description", "Test", "--kres", str(ROOT / "build/sys/host/kres"),
                                "--icons", str(ROOT / "user/sdk/examples/app/icon.txt")],
                               check=True, stdout=subprocess.DEVNULL)
                self.z.hid.fs2_add(name + ".APP", app.read_bytes())
        self.type(b"echo one\r")
        self.start(b"/fs/new.app", False)
        self.start(b"/fs/old.app", True)
        self.key()
        self.start(b"/fs/new.app", False)
        self.type(b"exit\r")
        self.back()

    def test_a_program_of_the_desktop(self):
        """It says so and the text stays."""
        self.type(b"echo one\r")
        above = self.display()[12 * 256:44 * 256]
        self.start(b"/system/files.exe", False)
        self.assertEqual(self.display()[12 * 256:44 * 256], above)
        self.type(b"exit\r")
        self.back()

    def test_programs_that_cannot_start(self):
        self.z.hid.fs2_add("TEXT.EXE", b"no program" * 9)
        self.z.hid.fs2_add("SHORT.EXE", b"KEX2")
        self.add("BAD.EXE", "build/sys/user/hello.exe", 0)
        exe = bytearray((ROOT / "build/sys/user/hello.exe").read_bytes())
        exe[6], exe[7] = 0, 9
        self.z.hid.fs2_add("BOARD.EXE", bytes(exe))
        self.type(b"echo one\r")
        above = self.display()[12 * 256:44 * 256]
        for name in (b"absent", b"text", b"short"):
            self.type(b"/fs/" + name + b".exe\r")
            self.assertEqual(self.display()[12 * 256:44 * 256], above, name)
        self.type(b"/fs/board.exe\r")
        self.until(lambda: self.place(2), 3000)
        self.settle()
        self.assertEqual(self.display()[12 * 256:44 * 256], above)
        self.type(b"exit\r")
        self.back()

    def test_a_shell_in_the_shell(self):
        self.bar = self.display()[:12 * 256]
        self.add("OLD.EXE", "build/sys/user/hello.exe", 0)
        self.start(b"/system/shell.exe", False)
        self.start(b"/fs/old.exe", True)
        # The one on the whole display starts others there.
        self.key()
        self.alive()
        self.type(b"exit\r")
        self.start(b"/fs/old.exe", True)
        self.key()
        self.alive()
        self.start(b"exclusive /system/shell.exe", True)
        for command in (b"/fs/old.exe\r", b"exit\r"):
            self.z.hid.hid_queue.extend(command)
            self.run_ms(3000)
            self.assertEqual(self.place(2), 0)
        self.key()
        self.alive()
        self.type(b"exit\r")
        self.back()

    def test_desktop_works_beside_a_busy_program(self):
        """It never waits. Quit ends it with the shell."""
        self.add("BUSY.EXE", "build/sys/user/spin.exe", 1)
        self.start(b"/fs/busy.exe 0", False)
        for i in range(8):
            at = (100 + 30 * i, 60 + 9 * i)
            self.gesture(at)
            self.assertEqual(self.sprite(0), at)
        clean = self.display()
        self.gesture(CUP)
        self.assertNotEqual(self.display(), clean)
        self.gesture((300, 150))
        self.assertEqual(self.display(), clean)
        self.gesture(MENU, QUIT)
        self.back()

    def test_a_menu_at_the_same_moment(self):
        """KView steps away only after its menu has gone."""
        self.add("OLD.EXE", "build/sys/user/hello.exe", 0)
        self.gesture((300, 150))
        menus = 0
        for ms in range(0, 28, 4):
            self.type(b"/fs/old.exe")
            self.gesture((CUP[0], CUP[1] + 40))
            self.z.hid.mouse_event(0, 0, -40)
            self.d.y -= 40
            self.run_ms(80)
            self.z.hid.mouse_event(1, 0, 0)
            self.run_ms(ms)
            self.z.hid.hid_queue.extend(b"\r")
            self.run_ms(80)
            self.z.hid.mouse_event(0, 0, 0)
            self.run_ms(500)
            if self.place(3):
                menus += 1
                self.run_ms(1000)
                self.assertEqual(self.place(2), 1)
                self.z.hid.hid_queue.extend(b"\x1b")
            self.until(lambda: self.place(AWAY) and not self.place(2), 3000)
            self.run_ms(1500)
            self.settle()
            self.key()
        print("menu first:", menus, "of 7")
        self.assertGreater(menus, 0)
        self.type(b"exit\r")
        self.back()

    def test_worksheet(self):
        """A program that fills all rows."""
        self.add("SC2KOS.EXE", "UserSoftware/SC2/build/user/sc2kos.exe")
        bar = self.display()[:12 * 256]
        self.start(b"/fs/sc2kos.exe", False)
        self.until(lambda: self.rows()[0].startswith(b"SC2"), 9000)
        self.settle()
        title = self.display()[12 * 256:20 * 256]
        for key in (b"\x1b[B", b"\x1b[B" * 20, b"12\r", b"?", b" ", b"/", b"b"):
            self.type(key)
            self.assertEqual(self.display()[:12 * 256], bar, key)
            self.assertEqual(self.place(4), 16, key)
        self.assertEqual(self.display()[12 * 256:12 * 256 + 60], title[:60])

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
