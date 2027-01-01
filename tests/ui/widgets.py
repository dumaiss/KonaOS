"""Windows and widgets on the desktop in build/konaos.bin.

How they look is for a person to judge, so pictures are only written to
tests/ui/build. The tests check what programs are told, that nothing wrong is
accepted, and that a partial repaint equals a complete one."""
import struct
import subprocess
import unittest

from replay import ProductionConsoleReplay, read_symbols
from tests.ui import clients, desktop
from tests.ui.clients import BAD, FOCUS, MS, NO_ROOM, OK, UNKNOWN, USER, picture

UNSUPPORTED = 5
SET_WIDGETS, UPDATE, SET_TEXT, ROWS = 0x20, 0x21, 0x22, 0x24
WIDGET, KEY, NEED_ROWS, SIZE, MENU, INPUT_LOST = 0x90, 0x91, 0x92, 0x93, 0x94, 0x95
PRESSED, CHANGED, OPENED = 1, 2, 3
DOWN, DRAG, UP = 5, 6, 7
CURSOR = 0x25
PANEL, LABEL, TABS, BUTTON, TOGGLE = 0, 1, 2, 3, 4
CYCLE, BAR, LIST, GRID, MATRIX, IMAGE = 6, 7, 8, 9, 10, 11
VISIBLE, ENABLED, FOCUSED, DEFAULT, BORDER, SMALL = 1, 2, 4, 8, 32, 64
ON = VISIBLE | ENABLED
ROOT = 255
F6, F10, END, PGDN = b"\x1b[17~", b"\x1b[21~", b"\x1b[F", b"\x1b[6~"


class NewDesktop(desktop.Desktop):
    """Boot to the empty desktop. Programs start from the menu."""

    def runTest(self):
        pass

    def start(self, files):
        built = desktop.ROOT / "build/sys/kview/user"
        self.r = ProductionConsoleReplay.open("build", "konaos.bin")
        self.exe = (built / "kview.exe").read_bytes()
        self.assertEqual(self.r.romfs_entries()["kview.exe"]["payload"], self.exe)
        self.symbols = read_symbols(built / "kview/kview.map")
        self.z = self.r.make_cpu(True, {})
        self.z.hid.fs2_add("APPS", directory=True)
        for name, payload in files.items():
            self.z.hid.fs2_add(f"APPS/{name}", payload)
        self.z.vdp.frame_period = 166667
        self.z.vdp.duration_model = True
        self.x, self.y = 256, 106
        self.reach("desk_wait")


def rec(id, kind, parent, flags, x, y, w, h, state=0, text=0, count=0, pos=0):
    return struct.pack("<4B4h4H", id, kind, parent, flags, x, y, w, h, state, text, count, pos)


class Widgets(clients.Clients):
    @classmethod
    def setUpClass(cls):
        subprocess.run(["make", "-C", str(USER.parents[1]), "build/user/window.exe"], check=True,
                       stdout=subprocess.DEVNULL)

    def setUp(self):
        self.d = NewDesktop()
        exe = (USER / "window.exe").read_bytes()
        self.symbols = read_symbols(USER / "window/window.map")
        self.d.start({"WINDOW.EXE": exe})
        self.z, self.r, self.e = self.d.z, self.d.r, self.d.event
        # What stays of this pattern was never used by the stack.
        low = self.phys(0, 56320)
        self.stack = low
        self.z.phys[low:low + 900] = b"\xa5" * 900

    def tearDown(self):
        used = self.z.phys[self.stack:self.stack + 900]
        free = len(used) - len(used.lstrip(b"\xa5"))
        print(f"{self._testMethodName}: {free} bytes of the desktop's stack never used")
        self.assertGreater(free, 100)

    def phys(self, pid, a):
        return (self.r.process_bytes(self.z, pid, 21 + (a >> 13), 1)[0] << 13) | (a & 0x1fff)

    def begin(self):
        """Applications in the cup menu, first entry. The file browser, which
        starts with the desktop, comes first."""
        self.until(lambda: any(self.used()), 8000)
        before = [self.state(p) for p in range(32)]
        for at in ((20, 5), (40, 27), (140, 27)):
            self.gesture(at)
        self.until(lambda: any(not before[p] and self.state(p) for p in range(1, 32)))
        self.until(lambda: any(self.used()[n] and not before[self.owner(n)] for n in range(6)),
                   8000)
        pid = next(self.owner(n) for n in range(6) if self.used()[n] and not before[self.owner(n)])
        self.run_ms(200)
        return pid

    def raw(self, pid, op, *words, data=None, at=0xe0):
        """Send one packet. Return its status, and the value of the result."""
        if data is not None:
            self.poke_page(pid, at, data)
        length = {UPDATE: 11, 0x29: 5}.get(op, 2 * len(words))
        status = self.do(pid, "r", op, length, *words, settle=0)
        return status, self.peek(pid, "value", 2)

    def widgets(self, pid, window, records, texts=b"\0", count=None):
        block = b"".join(records) + texts
        return self.raw(pid, SET_WIDGETS, window, 0xe0, len(block),
                        len(records) if count is None else count, data=block)

    def update(self, pid, window, id, what, state=0, count=0, pos=0, flags=0):
        return self.raw(pid, UPDATE, window, id | what << 8, state, count, pos, flags)

    def rows(self, pid, window, id, first, texts):
        data = b"".join(bytes([len(t)]) + t for t in texts)
        return self.raw(pid, ROWS, window, id | len(texts) << 8, first, 0xe0, len(data), data=data)

    def log(self, pid):
        n = self.peek(pid, "events")
        at = self.at(pid, "log")
        out = []
        for i in range(n):
            p = bytes(self.z.phys[at + 16 * i:at + 16 * i + 16])
            words = struct.unpack_from("<6H", p, 4)
            out.append((p[0],) + words[:(p[1] + 1) // 2])
        self.poke(pid, "events", b"\0")
        return out

    def windows(self):
        size = 64 + 19
        w = self.kview("window", 14 * size)
        return sum(1 for i in range(14) if w[size * i + 2])

    def check_repaint(self):
        """F6 through all windows paints each one again."""
        self.run_ms(100)
        before = self.screen()
        count = self.kview("desk", 300)[14 * 18 + 14]
        for _ in range(count):
            self.e(F6)
        self.run_ms(500)
        after = self.screen()
        if after != before:
            picture(before, "before"), picture(after, "after")
            diff = [i for i in range(len(before)) if before[i] != after[i]]
            self.fail(f"{len(diff)} bytes differ, first at x={diff[0] % 256 * 2} "
                      f"y={diff[0] // 256}")

    def gesture(self, *places, button=1):
        """Press at the first place, release at the last. The simulated mouse
        is absent when its queue is empty, so queue everything at once."""
        d = self.d
        steps = [(places[0], 0, 0), (places[0], button, button)] + [(at, 0, button) for at in places] + [(places[-1], 0, 0)] * 3
        for (x, y), pressed, buttons in steps:
            self.z.hid.mouse_reports.append((3, buttons, pressed, x - d.x, y - d.y, 0))
            d.x, d.y = x, y
        self.until(lambda: not self.z.hid.mouse_reports, 8000)
        self.run_ms(200)

    def form(self, pid, x=100, y=30):
        """A list of 1,000 rows, two buttons and a line of text."""
        self.assertEqual(self.do(pid, "c", 1, x, y, 240, 130), OK)
        texts = b"\0OK\0Cancel\0Nothing yet" + bytes(20)
        records = [rec(10, LIST, ROOT, ON | BORDER | FOCUSED, 8, 6, -8, 70, 0, 0, 1000),
                   rec(1, BUTTON, ROOT, ON | DEFAULT, 8, 84, 64, 15, 0, 1),
                   rec(2, BUTTON, ROOT, ON, 80, 84, 64, 15, 0, 4),
                   rec(3, LABEL, ROOT, ON, 8, -12, 0, 8, 0, 11, 30)]
        self.assertEqual(self.widgets(pid, 1, records, texts), (OK, 0))
        self.do(pid, "s", 1)
        print("SHOW", round(self.spent), "ms")

    def feed(self, pid):
        """Answer all requests for rows like a program."""
        asked = []
        for _ in range(8):
            self.run_ms(150)
            new = [w for w in self.log(pid) if w[0] == NEED_ROWS]
            if not new:
                return asked
            for _, window, idrows, first in new:
                n = idrows >> 8
                asked.append((first, n))
                self.assertEqual(self.rows(pid, window, idrows & 255, first,
                                           [b"Row %d" % (first + k + 1) for k in range(n)])[0], OK)
        self.fail("asks for ever")

    def test_list(self):
        p = self.begin()
        self.form(p)
        self.assertEqual(self.feed(p), [(0, 7)])
        self.check_repaint()
        self.log(p)
        # Keys work without the program. It learns the last selection.
        for _ in range(3):
            self.e(desktop.DOWN)
        self.run_ms(100)
        self.assertEqual([w[3] for w in self.log(p) if w[0] == WIDGET][-1], 3)
        self.e(END)
        self.run_ms(50)
        self.assertEqual(self.feed(p), [(994, 6)])
        self.check_repaint()
        self.e(b"\x1b[A" * 1)
        self.e(PGDN)
        self.feed(p)
        self.check_repaint()
        # One row at a time is moved in the picture. Compare with a full one.
        self.e(b"\x1b[H")
        self.feed(p)
        for y, row in ((113, 7), (113, 8), (113, 9), (52, 2)):
            self.gesture((325, y))
            asked = self.feed(p)
            self.assertEqual(asked[0][0], row)
            self.check_repaint()
            self.log(p)
        # New contents, fewer rows, then rows that come too late.
        self.assertEqual(self.update(p, 1, 10, 0x12, count=3), (OK, 0))
        self.assertEqual(self.feed(p), [(0, 3)])
        self.assertEqual(self.rows(p, 1, 10, 500, [b"late"])[0], OK)
        self.check_repaint()
        self.assertEqual(self.update(p, 1, 10, 0x02, count=5), (OK, 0))
        self.assertEqual(self.feed(p), [(3, 2)])
        self.assertEqual(self.rows(p, 1, 10, 1, [b"Rox 2 is longer now"])[0], OK)
        self.check_repaint()
        picture(self.screen(), "list")

    def hold(self, key, times):
        """A key every 33 ms, as the keyboard repeats it."""
        for _ in range(times):
            self.z.hid.hid_queue.extend(key)
            self.run_ms(33)

    def test_held_key(self):
        """The program gets its events while keys go on arriving. The list
        stops with the key, and no press is lost."""
        p = self.begin()
        self.form(p)
        self.feed(p)
        self.log(p)
        self.hold(desktop.DOWN, 20)
        early = self.log(p)
        rows = [w for w in early if w[0] == NEED_ROWS]
        self.assertTrue(rows, early)
        self.assertTrue([w for w in early if w[0] == WIDGET], early)
        n = rows[0][2] >> 8
        self.assertEqual(self.rows(p, 1, 10, rows[0][3], [b"Row"] * n)[0], OK)
        # Nobody answers the next request, and still the keys act.
        self.hold(desktop.DOWN, 20)
        self.run_ms(400)
        self.assertEqual([w[3] for w in self.log(p) if w[0] == WIDGET][-1], 40)
        self.run_ms(300)
        self.assertEqual([w for w in self.log(p) if w[0] == WIDGET], [])
        self.feed(p)
        self.check_repaint()
        # Another key behind a repeated one keeps its place.
        self.z.hid.hid_queue.extend(b"\x1b[A" * 10 + b"m" + desktop.DOWN * 3)
        self.run_ms(800)
        log = [w for w in self.log(p) if w[0] in (WIDGET, KEY)]
        at = log.index((KEY, 1, 10 | 1 << 8, ord("m")))
        self.assertEqual((log[at - 1][3], log[-1][3]), (30, 33))
        # A menu takes every press, also when they come at once.
        self.feed(p)
        self.e(F6)
        before = self.screen()
        self.z.hid.hid_queue.extend(F10 + desktop.DOWN * 3)
        self.run_ms(500)
        quick = self.screen()
        self.e(b"\x1b")
        self.run_ms(300)
        self.assertEqual(self.screen(), before)
        self.e(F10)
        for _ in range(3):
            self.e(desktop.DOWN)
            self.run_ms(100)
        self.assertEqual(self.screen(), quick)

    def test_buttons(self):
        p = self.begin()
        self.form(p)
        self.feed(p)
        self.gesture((130, 134))
        self.assertEqual(self.log(p), [(WIDGET, 1, 1 | PRESSED << 8, 0, 0)])
        # Leaving it before the release cancels.
        self.gesture((130, 134), (130, 90))
        self.assertEqual(self.log(p), [])
        self.check_repaint()
        self.log(p)
        # Tab to Cancel, press with the space bar, then letters.
        self.e(b"\t")
        self.e(b" ")
        self.e(b"m")
        self.run_ms(200)
        self.assertEqual(self.log(p), [(WIDGET, 1, 2 | PRESSED << 8, 0, 0),
                                       (KEY, 1, 2 | 1 << 8, ord("m"))])
        # A text that can change, and one that cannot.
        self.poke_page(p, 0xe0, b"x" * 31)
        self.assertEqual(self.raw(p, SET_TEXT, 1, 3, 0xe0, 30), (OK, 0))
        self.assertEqual(self.raw(p, SET_TEXT, 1, 3, 0xe0, 31), (BAD, 3))
        self.assertEqual(self.raw(p, SET_TEXT, 1, 1, 0xe0, 1), (BAD, 1))
        # Hide and show, disable, and take the focus away with it.
        self.assertEqual(self.update(p, 1, 2, 8, flags=ENABLED), (OK, 0))
        self.check_repaint()
        self.assertEqual(self.update(p, 1, 2, 8, flags=VISIBLE), (OK, 0))
        self.check_repaint()
        self.log(p)
        self.gesture((200, 134))
        self.run_ms(100)
        self.assertEqual(self.log(p), [])

    def test_wrong_blocks(self):
        p = self.begin()
        self.do(p, "c", 1, 100, 30, 240, 130)
        self.do(p, "s", 1)
        good = rec(1, BUTTON, ROOT, ON, 8, 8, 64, 15, 0, 1)
        text = b"\0OK\0"
        self.assertEqual(self.widgets(p, 1, [good], text), (OK, 0))
        before = self.screen()
        panel = rec(0, PANEL, ROOT, ON, 0, 0, 0, 0)
        lst = lambda **k: rec(k.pop("id", 9), LIST, ROOT, ON, 0, 0, k.pop("w", 0), 0, **k)
        for records, texts, wanted in (
                ([good, good], text, (BAD, 1)),
                ([good, rec(2, 12, ROOT, ON, 0, 0, 8, 8)], text, (UNSUPPORTED, 1)),
                ([rec(1, BUTTON, ROOT, ON, 7, 8, 64, 15)], text, (BAD, 0)),
                ([rec(1, BUTTON, 0, ON, 8, 8, 64, 15)], text, (BAD, 0)),
                ([good, rec(2, LABEL, 0, ON, 8, 8, 64, 15)], text, (BAD, 1)),
                ([rec(1, BUTTON, ROOT, ON, 8, 8, 64, 15, 0, 4)], text, (BAD, 0)),
                ([good], b"\0OK", (BAD, 0)),
                ([good, rec(2, LABEL, ROOT, ON, 8, 8, 64, 8, 0, 2)], text, (BAD, 1)),
                ([rec(1, LABEL, ROOT, ON, 8, 8, 64, 8, 0, 1, 3)], text, (BAD, 0)),
                ([rec(1, LABEL, ROOT, ON, 8, 8, 64, 8, 0, 1, 1)], text, (BAD, 0)),
                ([rec(1, LABEL, ROOT, ON | FOCUSED, 8, 8, 64, 8)], text, (BAD, 0)),
                ([rec(1, BUTTON, ROOT, ON, 8000, 8, 64, 15)], text, (BAD, 0)),
                ([rec(0, PANEL, ROOT, ON, 0, 0, 0, 0)]
                 + [rec(0, PANEL, k, ON, 0, 0, 0, 0) for k in range(10)], text, (BAD, 9)),
                ([lst(id=k + 1, count=5) for k in range(9)], text, (NO_ROOM, 8))):
            self.assertEqual(self.widgets(p, 1, records, texts), wanted, (records, texts))
        self.assertEqual(self.widgets(p, 1, [good], text, count=2)[0], BAD)
        self.assertEqual(self.widgets(p, 1, [good], text, count=41)[0], BAD)
        self.assertEqual(self.raw(p, SET_WIDGETS, 1, 0xdf, 24, 1)[0], BAD)
        self.assertEqual(self.raw(p, SET_WIDGETS, 1, 0x3f0, 24, 1)[0], BAD)
        self.assertEqual(self.raw(p, SET_WIDGETS, 7, 0xe0, 24, 1)[0], UNKNOWN)
        self.assertEqual(self.raw(p, 0x30, 1)[0], UNSUPPORTED)
        self.assertEqual(self.update(p, 1, 5, 1)[0], BAD)
        self.assertEqual(self.update(p, 1, 1, 2, count=9)[0], BAD)
        self.assertEqual(self.update(p, 1, 1, 0x20)[0], BAD)
        self.assertEqual(self.rows(p, 1, 1, 0, [b"x"])[0], BAD)
        self.assertEqual(self.screen(), before)
        self.check_repaint()
        # Rows whose lengths do not add up, and one that is too long.
        self.assertEqual(self.widgets(p, 1, [panel, lst(count=5)]), (OK, 0))
        self.assertEqual(self.raw(p, ROWS, 1, 9 | 2 << 8, 0, 0xe0, 5, data=b"\1x\3yz")[0], BAD)
        self.assertEqual(self.raw(p, ROWS, 1, 9 | 1 << 8, 0, 0xe0, 130, data=b"\x81" + b"x" * 129)[0], BAD)
        # All widgets go, and with them the page.
        self.assertEqual(self.widgets(p, 1, [], b""), (OK, 0))
        self.check_repaint()

    def test_program_that_does_not_read(self):
        """The desktop goes on, keeps 16 actions and tells once about more."""
        p = self.begin()
        self.form(p)
        self.feed(p)
        self.poke(p, "mute", b"\1")
        self.e(b"\t")
        for _ in range(30):
            self.e(b"x")
        for _ in range(40):
            self.e(b"\x1b[B")
        self.poke(p, "mute", b"\0")
        self.run_ms(800)
        log = self.log(p)
        self.assertEqual(sum(1 for w in log if w[0] == INPUT_LOST), 1)
        self.assertGreaterEqual(sum(w[2] >> 8 for w in log if w[0] == KEY), 16)
        self.e(b"y")
        self.run_ms(100)
        self.assertEqual(self.log(p)[-1], (KEY, 1, 1 | 1 << 8, ord("y")))

    def test_overlap_and_pages(self):
        audit = clients.test_shm_app.TestShmIntegratedApps()
        memory = clients.ProductionShellReplay.open("build", "konaos.bin", "konaos.map")
        p = self.begin()
        clean = self.screen()
        first = audit.ledger(memory, self.z)
        for turn in range(2):
            for n in range(1, 5):
                self.assertEqual(self.do(p, "c", n, 30 * n, 14 * n, 260, 120), OK)
                records = [rec(5, LIST, ROOT, ON | BORDER, 8, 6, -80, -20, 1, 0, 40),
                           rec(6, BUTTON, ROOT, ON | DEFAULT, -72, 10, 64, 15, 0, 1),
                           rec(0, PANEL, ROOT, ON | BORDER, 8, -14, -8, 9, 1, 0, 10, 2 * n)]
                self.assertEqual(self.widgets(p, n, records, b"\0Press\0"), (OK, 0))
                self.assertEqual(self.do(p, "s", n), OK)
                self.feed(p)
            self.check_repaint()
            self.feed(p)
            picture(self.screen(), "overlap")
            # Changes behind other windows.
            for n in (1, 2, 3):
                self.assertEqual(self.update(p, n, 5, 1, state=3), (OK, 0))
                self.assertEqual(self.update(p, n, 5, 4, pos=2), (OK, 0))
            self.feed(p)
            self.check_repaint()
            self.feed(p)
            for n in (2, 4, 1, 3):
                self.assertEqual(self.do(p, "x", n), OK)
                self.log(p)
            self.assertEqual(self.screen(), clean)
            self.assertEqual(audit.ledger(memory, self.z), first)


    def test_sizes(self):
        """Maximize, restore, size by keys and minimize. Lists keep their rows."""
        p = self.begin()
        sizes = lambda: [w[1:] for w in self.log(p) if w[0] == SIZE]
        self.assertEqual(self.raw(p, 0x10, 1, 60, 40, 200, 100, 0x100)[0], BAD)
        self.assertEqual(self.raw(p, 0x10, 1, 60, 40, 200, 100, 3)[0], OK)
        # Row memory filled to the last byte, then two bytes too many. Then
        # lists that would fit now, but not maximized.
        full = [rec(k, LIST, ROOT, ON, 0, 0, 198, 1020, 0, 0, 5) for k in (1, 2)]
        self.assertEqual(self.widgets(p, 1, full), (OK, 0))
        self.assertEqual(self.widgets(p, 1, full + [rec(3, LIST, ROOT, ON, 0, 0, 18, 10, 0, 0, 5)]),
                         (NO_ROOM, 2))
        wide = [rec(k, LIST, ROOT, ON, 0, 0, 0, 0, 0, 0, 5) for k in (1, 2, 3, 4)]
        self.assertEqual(self.widgets(p, 1, wide), (NO_ROOM, 3))
        self.assertEqual(self.widgets(p, 1, [
            rec(10, LIST, ROOT, ON | BORDER | FOCUSED, 8, 6, -8, -20, 0, 0, 100),
            rec(1, BUTTON, ROOT, ON, -72, -16, 64, 15, 0, 1)], b"\0OK\0"), (OK, 0))
        self.log(p)
        self.do(p, "s", 1)
        self.assertEqual(sizes(), [(1, 512, 201, 1)])
        self.feed(p)
        self.check_repaint()
        self.log(p)
        # At the end of the list a smaller and then a larger window.
        self.e(END)
        self.feed(p)
        self.log(p)
        for size in ((1, 196, 87, 0), (1, 512, 201, 1), (1, 196, 87, 0)):
            self.e(b"\x12")
            self.run_ms(300)
            self.assertEqual(sizes(), [size])
            self.update(p, 1, 10, 0x10)  # all rows again
            self.feed(p)
            self.check_repaint()
            self.log(p)
        # Window menu, Size, with the arrows. Then Minimize and back.
        def command(y):
            self.gesture((60, 5))
            self.gesture((70, y))
        command(46)
        for key in (b"\x1b[C", b"\x1b[C", b"\x1b[B", b"\r"):
            self.e(key)
        self.run_ms(400)
        self.assertEqual(sizes(), [(1, 212, 91, 0)])
        self.feed(p)
        self.check_repaint()
        self.log(p)
        command(26)
        self.run_ms(200)
        self.assertEqual(sizes(), [(1, 212, 91, 2)])
        command(76)
        self.run_ms(400)
        self.assertEqual(sizes(), [(1, 212, 91, 0)])
        self.check_repaint()


    def item(self, command, text, flags=0, key=0):
        return struct.pack("<HBH", command, flags, key) + text + b"\0"

    def test_menus(self):
        p = self.begin()
        self.form(p)
        self.feed(p)
        self.log(p)
        item = self.item
        block = (b"\2File\0\3" + item(1, b"Open...", key=15) + b"\0\0" + item(0x1234, b"Quit", key=17)
                 + b"Edit\0\1" + item(3, b"Gray", 1, 5))
        put = lambda data: self.raw(p, 0x28, 1, 0xe0, len(data), data=data)[0]
        self.assertEqual(put(block), OK)
        for wrong in (block[:-1], block + b"x", b"\7" + block[1:], b"\1\0\1" + item(1, b"x"),
                      b"\1File\0\0", b"\1File\0\1" + item(0xf001, b"x"), b"\1File\0\1" + item(1, b""),
                      b"\1File\0\1" + item(1, b"x" * 33), b"\1File\0\1" + item(1, b"x", 4)):
            self.assertEqual(put(wrong), BAD, wrong)
        # Shortcuts, but not the gray one, and the mouse. File starts at 40.
        self.e(b"\x0f"), self.e(b"\x11"), self.e(b"\x05")
        self.run_ms(100)
        self.assertEqual(self.log(p), [(MENU, 1, 1), (MENU, 1, 0x1234), (KEY, 1, 10 | 1 << 8, 5)])
        before = self.screen()
        self.gesture((50, 5))
        picture(self.screen(), "menu")
        self.gesture((60, 32))
        self.run_ms(100)
        self.assertEqual(self.log(p), [(MENU, 1, 0x1234)])
        self.assertEqual(self.screen(), before)
        # Enable the gray one. Then by keys: F10, twice right, Enter.
        self.assertEqual(self.raw(p, 0x29, 1, 3, 0)[0], OK)
        self.assertEqual(self.raw(p, 0x29, 1, 9, 0)[0], BAD)
        for key in (F10, b"\x1b[B", b"\x1b[A", b"\x1b[C", b"\x1b[C", b"\r"):
            self.e(key)
        self.run_ms(100)
        self.assertEqual(self.log(p)[-1:], [(MENU, 1, 3)])
        self.assertEqual(put(b""), OK)
        self.check_repaint()

    def test_context(self):
        """The right button opens a menu for what is under it, and the middle
        one goes to the next window."""
        p = self.begin()
        self.form(p)
        self.feed(p)
        block = b"\1File\0\2" + self.item(1, b"Open") + self.item(2, b"Close")
        self.assertEqual(self.raw(p, 0x28, 1, 0xe0, len(block), data=block)[0], OK)
        self.log(p)
        # The first row is at y=58. A click selects it, and the menu stays.
        before = self.screen()
        self.gesture((150, 58), button=2)
        picture(self.screen(), "context")
        self.assertNotEqual(self.screen(), before)
        self.gesture((170, 76))
        log = self.log(p)
        self.assertEqual(log[-1], (MENU, 1, 2))
        self.assertIn((WIDGET, 1, 10 | 8 << 8, 0, 0), log)
        self.check_repaint()
        # Press, drag and release. Trembling is no choice, Escape ends it.
        self.gesture((150, 58), (170, 65), (170, 66), button=2)
        self.assertEqual(self.log(p)[-1], (MENU, 1, 1))
        before = self.screen()
        self.gesture((150, 58), (156, 62), button=2)
        self.assertNotEqual(self.screen(), before)
        self.e(b"\x1b")
        self.run_ms(100)
        self.assertEqual(self.screen(), before)
        self.assertFalse([w for w in self.log(p) if w[0] == MENU])
        # At the edge the menu covers the pointer. The cup menu and its side.
        for at in ((500, 200), (300, 180)):
            self.gesture(at, button=2)
            picture(self.screen(), "context-cup")
            for key in (b"\x1b[D", b"\x1b[B", b"\x1b[B", b"\x1b[C"):
                self.e(key)
            self.run_ms(100)
            picture(self.screen(), "context-side")
            self.e(b"\x1b")
            self.run_ms(100)
            self.assertEqual(self.screen(), before)
        # The title has the Window menu.
        self.gesture((200, 35), button=2)
        picture(self.screen(), "context-title")
        self.e(b"\x1b")
        self.run_ms(100)
        self.assertEqual(self.screen(), before)
        # Three windows in turn, wherever the pointer is.
        for n in (2, 3):
            self.assertEqual(self.do(p, "c", n, 20 * n, 100, 160, 60), OK)
            self.do(p, "s", n)
        self.run_ms(200)
        first = self.screen()
        seen = []
        for _ in range(3):
            self.gesture((480, 190), button=4)
            seen.append(self.screen())
        self.assertEqual(len(set(seen)), 3)
        self.assertEqual(seen[2], first)
        # One behind comes forward together with its menu.
        self.gesture((150, 58), button=2)
        self.gesture((170, 66))
        self.assertEqual(self.log(p)[-1], (MENU, 1, 1))

    def test_dialog(self):
        p = self.begin()
        for n in range(1, 5):
            self.assertEqual(self.do(p, "c", n, 40 * n, 20 * n, 200, 100), OK)
            self.do(p, "s", n)
        self.assertEqual(self.do(p, "c", 5, 40, 20, 200, 100), NO_ROOM)
        create = lambda id, flags: self.raw(p, 0x10, id, 0xffff, 0xffff, 200, 80, flags)[0]
        self.log(p)
        self.assertEqual(create(9, 5), BAD)
        self.assertEqual(create(9, 12), OK)
        self.assertEqual(create(10, 12), NO_ROOM)
        ok, cancel = rec(1, BUTTON, ROOT, ON | DEFAULT, 8, 40, 64, 15, 0, 22), rec(2, BUTTON, ROOT, ON, 80, 40, 64, 15, 0, 25)
        field = rec(7, 5, ROOT, ON | FOCUSED, 8, 20, 60, 12, 0x8000, 1, 20, 99)
        text = b"\0old" + bytes(18) + b"OK\0Cancel\0"
        self.assertEqual(self.widgets(p, 9, [field, ok, cancel], text), (OK, 0))
        self.do(p, "s", 9)
        print("dialog SHOW", round(self.spent), "ms")
        self.assertIn((0x82, 9, 160, 90), self.log(p))
        # The other windows stay below, even when one is asked for.
        self.do(p, "s", 1)
        front = self.kview("desk", 300)[14 * 18 + 15]
        self.assertEqual(self.kview("window", 14 * 83)[83 * front], 9)
        self.gesture((50, 25))
        self.log(p)
        self.e(b"Kona coffeex")
        self.e(b"\x7f")
        self.e(b"\x1b[H"), self.e(b"My "), self.e(b"\x1b[F"), self.e(b"!")
        self.run_ms(200)
        self.assertEqual(self.log(p)[-1], (WIDGET, 9, 7 | CHANGED << 8, 15, 0))
        get = lambda room: self.raw(p, 0x23, 9, 7, 0xe0, room)
        self.assertEqual(get(14), (NO_ROOM, 15))
        self.assertEqual(get(40), (OK, 15))
        self.e(b"\r")
        self.run_ms(100)
        self.assertEqual([w for w in self.log(p) if w[0] == WIDGET], [(WIDGET, 9, 1 | PRESSED << 8, 0, 0)])
        self.e(b"\x1b")
        self.run_ms(300)
        self.assertEqual([w for w in self.log(p) if w[0] == WIDGET], [(WIDGET, 9, 2 | PRESSED << 8, 0, 0)])
        # A question above the dialog. It stays there, and closing it returns.
        self.assertEqual(self.do(p, "x", 1), OK)
        self.assertEqual(create(10, 12), OK)
        self.do(p, "s", 10)
        front = lambda: self.kview("window", 14 * 83)[83 * self.kview("desk", 300)[14 * 18 + 15]]
        self.assertEqual(front(), 10)
        self.do(p, "s", 9)
        self.assertEqual(front(), 10)
        self.do(p, "s", 2)
        self.assertEqual(front(), 10)
        self.assertEqual(self.do(p, "x", 10), OK)
        self.assertEqual(front(), 9)
        self.assertEqual(self.do(p, "x", 9), OK)
        self.check_repaint()

    def reasons(self, pid):
        return [w[2:] for w in self.log(pid) if w[0] == WIDGET]

    def test_grid(self):
        """Rows with colours, the cursor, and every key and place for the program."""
        p = self.begin()
        self.assertEqual(self.do(p, "c", 1, 100, 30, 240, 100), OK)
        grid = rec(7, GRID, ROOT, ON | BORDER | FOCUSED, 8, 6, -8, 60, 0, 0, 100)
        self.assertEqual(self.widgets(p, 1, [grid]), (OK, 0))
        self.do(p, "s", 1)

        def rows(first, texts, colour=0):
            data = b"".join(bytes([len(t)]) + b"".join(bytes([c, colour]) for c in t) for t in texts)
            return self.raw(p, ROWS, 1, 7 | len(texts) << 8, first, 0xe0, len(data), data=data)[0]

        def feed():
            for _ in range(6):
                self.run_ms(150)
                asked = [w for w in self.log(p) if w[0] == NEED_ROWS]
                if not asked:
                    return
                for _, window, idrows, first in asked:
                    for k in range(first, first + (idrows >> 8)):
                        self.assertEqual(rows(k, [b"Line %d of the text" % k], 0x53 if k % 3 else 0), OK)
        feed()
        self.check_repaint()
        self.log(p)
        cursor = lambda column, line, show=0: self.raw(p, CURSOR, 1, 7 | show << 8, column, line)[0]
        plain = self.screen()
        self.assertEqual(cursor(3, 2), OK)
        self.assertNotEqual(self.screen(), plain)
        self.check_repaint()
        self.assertEqual(rows(2, [b"Lime 2"]), OK)
        self.check_repaint()
        self.assertEqual(rows(2, [b"Line 2 of the text"], 0x53), OK)
        self.assertEqual(cursor(0, 0), OK)
        self.assertEqual(self.screen(), plain)
        self.assertEqual(cursor(5, 60, 1), OK)
        feed()
        self.check_repaint()
        self.assertEqual(cursor(5, 61, 1), OK)
        feed()
        self.check_repaint()
        self.assertEqual(cursor(0xffff, 0, 0), OK)
        self.assertEqual(self.update(p, 1, 7, 4, pos=0), (OK, 0))
        feed()
        self.log(p)
        for key in b"a\t\r":
            self.e(bytes([key]))
        self.run_ms(100)
        self.assertEqual([w[2:4] for w in self.log(p)], [(7 | 1 << 8, k) for k in b"a\t\r"])
        # The text begins at x=100+2+8+4, y=30+12+6+1.
        self.gesture((114 + 6 * 4 + 2, 49 + 3), (114 + 6 * 9 + 2, 49 + 8 * 3 + 3))
        self.run_ms(100)
        self.assertEqual(self.reasons(p), [(7 | DOWN << 8, 4, 0), (7 | DRAG << 8, 9, 3), (7 | UP << 8, 9, 3)])
        self.assertEqual(rows(0, [b"x" * 128]), BAD)
        self.assertEqual(self.raw(p, CURSOR, 1, 7 | 2 << 8, 0, 0)[0], BAD)
        self.assertEqual(self.raw(p, CURSOR, 1, 8, 0, 0)[0], BAD)

    def test_settings(self):
        """Tabs, toggles, cycles, bars and a matrix, by keys and mouse."""
        p = self.begin()
        self.assertEqual(self.do(p, "c", 1, 60, 30, 400, 150), OK)
        text, at = b"\0", {}
        for name, t in (("tabs", b"One\0Two\0Three\0"), ("a", b"Check\0"), ("b", b"Left\0"), ("c", b"Right\0"),
                        ("few", b"Slow\0Fast\0"), ("many", b"a\0b\0c\0d\0e\0f\0"),
                        ("cells", b"".join(b"%d\0" % k for k in range(12)))):
            at[name] = len(text)
            text += t
        records = [rec(1, TABS, ROOT, ON | FOCUSED, 0, 2, 0, 13, 0, at["tabs"], 3),
                   rec(2, TOGGLE, ROOT, ON, 8, 20, 80, 9, 0, at["a"]),
                   rec(3, TOGGLE, ROOT, ON, 8, 32, 80, 9, 0x81, at["b"]),
                   rec(4, TOGGLE, ROOT, ON, 8, 44, 80, 9, 1, at["c"]),
                   rec(5, CYCLE, ROOT, ON, 100, 20, 100, 12, 0, at["few"], 2, 9),
                   rec(6, CYCLE, ROOT, ON, 100, 40, 100, 12, 0, at["many"], 6, 1),
                   rec(7, BAR, ROOT, ON, 100, 60, 100, 9, 1, 0, 10, 99),
                   rec(8, BAR, ROOT, ON, 100, 80, 100, 10, 0, 20, 100, 99),
                   rec(9, BAR, ROOT, ON, 210, 20, 10, 80, 0, 20, 100, 0),
                   rec(10, MATRIX, ROOT, ON, 240, 20, 122, 46, 0, at["cells"], 4 | 3 << 8, 99)]
        self.assertEqual(self.widgets(p, 1, records, text), (OK, 0))
        self.do(p, "s", 1)
        self.run_ms(300)
        self.check_repaint()
        picture(self.screen(), "settings")
        self.log(p)
        right, left, up, down = b"\x1b[C", b"\x1b[D", b"\x1b[A", b"\x1b[B"

        def keys(*all):
            for k in all:
                self.e(k)
            self.run_ms(150)
            return self.reasons(p)
        c = lambda id, value: (id | CHANGED << 8, value, 0)
        self.assertEqual(keys(right), [c(1, 1)])
        self.assertEqual(keys(left), [c(1, 0)])
        self.assertEqual(keys(left), [])
        self.assertEqual(keys(b"\t", b" "), [c(2, 128)])
        self.assertEqual(keys(b" "), [c(2, 0)])
        self.assertEqual(keys(b"\t", b" "), [])
        self.assertEqual(keys(b"\t", b" "), [c(4, 128)])
        self.check_repaint()
        self.log(p)
        self.assertEqual(keys(b"\t", b" "), [c(5, 1)])
        self.assertEqual(keys(down), [])
        self.assertEqual(keys(b"\t", down), [c(6, 2)])
        before = self.screen()
        self.assertEqual(keys(b" "), [])
        picture(self.screen(), "popup")
        self.assertEqual(keys(b"\x1b"), [])
        self.assertEqual(self.screen(), before)
        self.assertEqual(keys(b" ", down, down, b"\r"), [c(6, 4)])
        self.assertEqual(keys(b"\t", left), [c(7, 9)])
        self.assertEqual(keys(b"\x1b[H"), [c(7, 0)])
        # Tab passes over the bars, which are for the mouse.
        self.assertEqual(keys(b"\t", down), [c(10, 0)])
        self.assertEqual(keys(down, right, b"\r")[-2:], [c(10, 5), (10 | PRESSED << 8, 5, 0)])
        self.check_repaint()
        self.log(p)
        # Inside begins at x=62, y=42. The bar across: arrow, track, thumb.
        self.gesture((62 + 104, 42 + 85))
        self.assertEqual(self.reasons(p), [c(8, 79)])
        self.gesture((62 + 118, 42 + 85))
        self.assertEqual(self.reasons(p), [c(8, 59)])
        self.gesture((62 + 160, 42 + 85), (62 + 105, 42 + 85))
        self.assertEqual(self.reasons(p)[-1], c(8, 0))
        self.gesture((62 + 214, 42 + 95))
        self.assertEqual(self.reasons(p), [c(9, 1)])
        self.gesture((62 + 240 + 95, 42 + 25))
        self.assertEqual(self.reasons(p), [c(10, 3), (10 | PRESSED << 8, 3, 0)])
        self.gesture((62 + 70, 42 + 8))
        self.assertEqual(self.reasons(p), [c(1, 2)])
        self.gesture((62 + 120, 42 + 45), (62 + 120, 42 + 65))
        self.run_ms(200)
        self.assertEqual(self.reasons(p), [c(6, 1)])
        self.check_repaint()
        # What the program changes itself is not reported. Wrong values.
        self.log(p)
        self.assertEqual(self.update(p, 1, 8, 7, state=50, count=200, pos=999), (OK, 0))
        self.assertEqual(self.update(p, 1, 1, 1, state=1), (OK, 0))
        self.assertEqual(self.update(p, 1, 10, 4, pos=0xffff), (OK, 0))
        self.check_repaint()
        self.assertEqual(self.reasons(p), [])
        self.assertEqual(self.update(p, 1, 6, 2, count=3)[0], BAD)
        for wrong in (rec(1, TABS, ROOT, ON, 0, 0, 0, 13, 0, 1, 17), rec(1, CYCLE, ROOT, ON, 0, 0, 80, 12, 0, 1, 0),
                      rec(1, MATRIX, ROOT, ON, 0, 0, 80, 12, 0, 1, 5), rec(1, TABS, ROOT, ON, 0, 0, 0, 13, 0, 0, 2),
                      rec(1, CYCLE, ROOT, ON, 0, 0, 80, 12, 0, 1, 3)):
            self.assertEqual(self.widgets(p, 1, [wrong], b"\0a\0b\0")[0], BAD)

    def test_image(self):
        p = self.begin()
        self.assertEqual(self.do(p, "c", 1, 60, 30, 300, 100), OK)
        images = [rec(1, IMAGE, ROOT, ON | BORDER, 8, 6, 68, 42, 0, 0, 100),
                  rec(2, IMAGE, ROOT, ON, 100, 6, 64, 40, 1, 0, 40)]
        self.assertEqual(self.widgets(p, 1, images), (OK, 0))
        self.do(p, "s", 1)

        def feed():
            for _ in range(8):
                self.run_ms(150)
                asked = [w for w in self.log(p) if w[0] == NEED_ROWS]
                if not asked:
                    return
                for _, window, idrows, first in asked:
                    id, n = idrows & 255, idrows >> 8
                    self.assertLessEqual(n, 40)
                    while n:
                        k = min(n, 16)
                        wide = 16 if id == 1 else 32
                        texts = [bytes([(first + j) * 7 + i & 255 if id == 1 else (first + j) % 15 * 17
                                        for i in range(wide)]) for j in range(k)]
                        self.assertEqual(self.rows(p, 1, id, first, texts)[0], OK)
                        first, n = first + k, n - k
            self.fail("asks for ever")
        feed()
        picture(self.screen(), "image")
        # A row of colour 7 in the deep picture: x=60+2+100, y=30+12+6.
        line = self.screen()[256 * (48 + 7) + 81:][:32]
        self.assertEqual(line, b"\x77" * 32)
        self.check_repaint()
        self.log(p)
        for pos in (3, 60, 59, 0):
            self.assertEqual(self.update(p, 1, 1, 4, pos=pos), (OK, 0))
            feed()
            self.check_repaint()
            self.log(p)
        self.assertEqual(self.update(p, 1, 1, 1, state=1)[0], BAD)
        self.assertEqual(self.widgets(p, 1, [rec(1, IMAGE, ROOT, ON, 0, 0, 200, 150, 1, 0, 9)]), (NO_ROOM, 0))


def load_tests(loader, tests, pattern):
    """Leave out what the two classes inherit."""
    return unittest.TestSuite(Widgets(name) for name in Widgets.__dict__
                              if name.startswith("test_"))


if __name__ == "__main__":
    unittest.main()
