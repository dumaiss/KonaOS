"""Programs with windows on the mapped production desktop."""
from pathlib import Path
import subprocess
import unittest

from replay import read_symbols, v9958_screen
from tests import test_shm_app
from tests.test_production_shell import ProductionShellReplay
from tests.ui import desktop

USER = Path(__file__).with_name("build") / "user"
OK, BAD, UNKNOWN, DUPLICATE, NO_ROOM = range(5)
RESULT, CLOSE_REQUEST, MOVED, FOCUS = 0x80, 0x81, 0x82, 0x83
MS = 10_000


def picture(vram, name):
    """Write a PGM next to the test programs, for a person to look at."""
    grey = [0, 85, 170, 255] + [128] * 11 + [0]
    pixels = bytes(grey[v] for b in vram for v in (b >> 4, b & 15))
    (USER.parent / f"{name}.pgm").write_bytes(b"P5 512 212 255\n" + pixels)


class Clients(unittest.TestCase):
    def setUp(self):
        self.d = desktop.Desktop()
        self.exe = (USER / "window.exe").read_bytes()
        self.symbols = read_symbols(USER / "window/window.map")
        self.d.start(0, files={"WINDOW.EXE": self.exe})
        self.z, self.r = self.d.z, self.d.r
        self.e = self.d.event
        self.e(desktop.DOWN)

    # --- a program's variables, through its own page table
    def at(self, pid, name):
        a = self.symbols["_" + name]
        return (self.r.process_bytes(self.z, pid, 21 + (a >> 13), 1)[0] << 13) | (a & 0x1fff)

    def peek(self, pid, name, size=1):
        at = self.at(pid, name)
        return int.from_bytes(self.z.phys[at:at+size], "little")

    def poke(self, pid, name, data):
        at = self.at(pid, name)
        self.z.phys[at:at+len(data)] = data

    def state(self, pid):
        return self.r.process_bytes(self.z, pid, 49, 1)[0]

    def run_ms(self, ms):
        end = self.z.tstates + ms * MS
        while self.z.tstates < end:
            self.z.run(20_000)

    def until(self, what, ms=4000):
        end = self.z.tstates + ms * MS
        while not what():
            self.assertLess(self.z.tstates, end, "timeout")
            self.z.run(5_000)

    def begin(self):
        """Open the selected program beside the desktop. Return its slot."""
        before = [self.state(p) for p in range(32)]
        self.e(b"b")
        pid = next(p for p in range(1, 32) if not before[p] and self.state(p))
        self.until(lambda: any(self.used()[n] and self.owner(n) == pid for n in range(6)))
        self.run_ms(200)
        return pid

    def kview(self, name, size):
        """KView keeps its page table in its slot like every program."""
        a = self.d.symbols["_" + name]
        at = (self.r.process_bytes(self.z, self.d.root() or 0, 21 + (a >> 13), 1)[0] << 13) | (a & 0x1fff)
        return bytes(self.z.phys[at:at+size])

    def used(self):
        c = self.kview("client", 60)
        return [c[10*n+5] for n in range(6)]

    def owner(self, n):
        return self.kview("client", 60)[10*n]

    def windows(self):
        w = self.kview("window", 8 * 73)
        return sum(1 for i in range(8) if w[73*i+2])

    def do(self, pid, op, *a, text=None, settle=150):
        a = (list(a) + [0] * 8)[:8]
        self.poke(pid, "a", b"".join(v.to_bytes(2, "little") for v in a))
        if text is not None:
            self.poke(pid, "text", text + b"\0")
        self.poke(pid, "go", op.encode())
        t = self.z.tstates
        self.until(lambda: not self.peek(pid, "go"))
        self.spent = (self.z.tstates - t) / MS
        status = self.peek(pid, "status", 2)
        if settle:
            self.run_ms(settle)
        return status - 65536 if status > 32767 else status

    def log(self, pid):
        """Return and forget all events: (op, id, further words)."""
        n = self.peek(pid, "events")
        at = self.at(pid, "log")
        out = []
        for i in range(n):
            p = bytes(self.z.phys[at+16*i:at+16*i+16])
            self.assertEqual(p[2:4], b"\0\0")
            words = [int.from_bytes(p[4+2*k:6+2*k], "little") for k in range(3)]
            out.append((p[0],) + tuple(words[:(p[1]+1)//2]))
        self.poke(pid, "events", b"\0")
        return out

    def screen(self):
        return bytes(self.z.vdp.vram[:212*256])

    def check_repaint(self):
        """Partial repaints must equal complete ones. Tab sends the front
        window back with a full redraw; after all windows the order returns."""
        before = self.screen()
        count = self.kview("desk", 300)[12*18+12]
        for _ in range(count):
            self.e(b"\t")
        self.run_ms(300)
        if self.screen() != before:
            diff = [i for i in range(len(before)) if before[i] != self.z.vdp.vram[i]]
            self.fail(f"{len(diff)} bytes differ, first at "
                      f"x={diff[0] % 256 * 2} y={diff[0] // 256}")

    def test_one_window(self):
        clean = self.screen()
        p = self.begin()
        self.assertEqual(self.screen(), clean)
        self.assertEqual(self.do(p, "c", 1, 100, 40, 200, 80), OK)
        self.assertEqual(self.do(p, "t", 1, text=b"Notes"), OK)
        self.assertEqual((self.screen(), self.log(p)), (clean, []))
        self.assertEqual(self.do(p, "s", 1), OK)
        print("SHOW", self.spent, "ms")
        self.assertEqual(self.log(p), [(FOCUS, 1, 1)])
        self.assertEqual(self.d.area(102, 52, 196, 66), b"\x33" * (98 * 66))
        # Nothing happens the second time.
        self.assertEqual(self.do(p, "s", 1), OK)
        self.assertEqual(self.log(p), [])
        self.check_repaint()
        self.log(p)
        # Drag it over the System window and back out over the bar.
        self.e(pos=(190, 45), pressed=1, buttons=1, ready="ui_poll")
        self.e(pos=(120, 65), buttons=1, ready="ui_poll")
        self.assertEqual(self.log(p), [])
        self.e(pos=(120, 65))
        self.run_ms(200)
        self.assertEqual(self.log(p), [(MOVED, 1, 30, 60)])
        self.check_repaint()
        self.log(p)
        self.e(pos=(120, 65), pressed=1, buttons=1, ready="ui_poll")
        self.e(pos=(0, 0), buttons=1, ready="ui_poll")
        self.e(pos=(0, 0))
        self.run_ms(200)
        self.assertEqual(self.log(p), [(MOVED, 1, 0, 11)])
        # The box asks, however often, and the program decides.
        self.poke(p, "mute", b"\1")
        for _ in range(3):
            self.e(pos=(12, 17), pressed=1, buttons=1)
            self.e(pos=(12, 17))
        self.poke(p, "mute", b"\0")
        self.run_ms(300)
        # The first request is sent at once; the other two may join it.
        asked = self.log(p)
        self.assertIn(asked, [[(CLOSE_REQUEST, 1)] * n for n in (1, 2, 3)])
        self.assertEqual(self.windows(), 1)
        self.assertEqual(self.do(p, "x", 1), OK)
        self.assertEqual((self.windows(), self.log(p)), (0, []))
        self.assertEqual(self.screen(), clean)
        # Keys go to the front folder again.
        self.assertEqual(self.do(p, "x", 1), UNKNOWN)
        self.assertEqual(self.do(p, "d"), 0)
        self.assertEqual(sum(self.used()), 0)
        self.assertEqual(self.do(p, "k"), 0)
        self.assertEqual(sum(self.used()), 1)

    def test_two_copies(self):
        clean = self.screen()
        p, q = self.begin(), self.begin()
        for pid, x in ((p, 40), (q, 90)):
            self.assertEqual(self.do(pid, "c", 1, x, 30, 180, 90), OK)
            self.assertEqual(self.do(pid, "c", 2, x + 100, 70, 160, 100), OK)
            self.assertEqual(self.do(pid, "t", 1, text=b"Notes %d" % pid), OK)
            self.assertEqual(self.do(pid, "t", 2, text=b"A long title " * 4 + b"end 9876543"), OK)
            self.assertEqual(self.do(pid, "s", 1), OK)
            self.assertEqual(self.do(pid, "s", 2), OK)
        self.assertEqual(self.log(p), [(FOCUS, 1, 1), (FOCUS, 1, 0), (FOCUS, 2, 1), (FOCUS, 2, 0)])
        self.assertEqual(self.log(q), [(FOCUS, 1, 1), (FOCUS, 1, 0), (FOCUS, 2, 1)])
        self.check_repaint()
        self.log(p), self.log(q)
        picture(self.screen(), "two-copies")
        # A title in the background repaints only what is visible of it.
        self.assertEqual(self.do(p, "t", 1, text=b"Changed"), OK)
        self.check_repaint()
        self.log(p), self.log(q)
        # SHOW brings a visible window to the front.
        self.assertEqual(self.do(p, "s", 1), OK)
        self.assertEqual((self.log(p), self.log(q)), ([(FOCUS, 1, 1)], [(FOCUS, 2, 0)]))
        self.check_repaint()
        self.log(p), self.log(q)
        # Close window 2 in one copy only, from behind: no focus changes.
        self.assertEqual(self.do(q, "x", 2), OK)
        self.assertEqual((self.log(p), self.log(q), self.windows()), ([], [], 3))
        self.check_repaint()
        self.log(p), self.log(q)
        # Close the front one: no FOCUS(0) for it, the next one is told.
        self.assertEqual(self.do(p, "x", 1), OK)
        told = self.log(p) + self.log(q)
        self.assertEqual(len(told), 1)
        self.assertEqual((told[0][0], told[0][2]), (FOCUS, 1))
        # Its number may be used again at once, and the program may just end.
        self.assertEqual(self.do(p, "c", 1, 40, 30, 80, 32), OK)
        self.assertEqual(self.windows(), 3)
        self.check_repaint()
        self.kill(p)
        self.assertEqual((self.windows(), sum(self.used())), (1, 1))
        self.check_repaint()
        self.kill(q)
        self.assertEqual((self.windows(), sum(self.used())), (0, 0))
        self.assertEqual(self.screen(), clean)

    def kill(self, pid):
        """Mark it as KILL does. The common exit does the rest."""
        self.poke(pid, "go", b"q")
        self.until(lambda: not self.state(pid), 6000)
        self.run_ms(400)

    def test_wrong_commands(self):
        clean = self.screen()
        p = self.begin()
        do = lambda *a, **k: self.do(p, *a, settle=0, **k)
        for a in ((0, 20, 20, 200, 80), (1, 20, 20, 0, 80), (1, 20, 20, 78, 80),
                  (1, 20, 20, 201, 80), (1, 20, 20, 514, 80), (1, 20, 20, 200, 31),
                  (1, 20, 20, 200, 202), (1, 20, 20, 0xffc8, 80)):
            self.assertEqual(do("c", *a), BAD, a)
        self.assertEqual(self.windows(), 0)
        self.assertEqual(do("s", 1), UNKNOWN)
        self.assertEqual(do("s", 0), BAD)
        self.assertEqual(do("r", 0x10, 10, 1, 20, 20), BAD)
        self.assertEqual(do("r", 0x14, 2, 1), BAD)
        self.assertEqual(do("r", 0x12, 4, 1), BAD)
        self.assertEqual(do("r", 1, 12, 1, 2, 3), 0x102)
        # Off the desktop: corrected, and told after the result.
        self.assertEqual(do("c", 1, 501, 0xffff, 200, 80), OK)
        self.run_ms(150)
        self.assertEqual(self.log(p), [(MOVED, 1, 312, 132)])
        self.assertEqual(do("c", 1, 0, 11, 200, 80), DUPLICATE)
        self.assertEqual(do("c", 2, 0, 11, 512, 201), OK)
        self.assertEqual(do("c", 65535, 0, 11, 80, 32), OK)
        self.assertEqual(do("c", 4, 31, 11, 80, 32), OK)
        self.run_ms(150)
        self.assertEqual(self.log(p), [(MOVED, 4, 30, 11)])
        self.assertEqual(do("c", 5, 0, 11, 80, 32), NO_ROOM)
        # Titles at the edges of the slot. The library writes at 0E0h.
        self.assertEqual(do("t", 1, text=b"x" * 63), OK)
        self.assertEqual(do("t", 1, text=b"x" * 64), BAD)
        self.assertEqual(do("t", 1, text=b""), OK)
        for at in (1, 0xdf, 0x400, 0xffff):
            self.assertEqual(do("r", 0x11, 4, 1, at), BAD, at)
        self.assertEqual(do("r", 0x11, 4, 1, 0x3ff), OK)
        self.poke_page(p, 0x3c0, bytes([63]) + b"y" * 63)
        self.assertEqual(do("r", 0x11, 4, 1, 0x3c0), OK)
        self.poke_page(p, 0x3c1, bytes([63]))
        self.assertEqual(do("r", 0x11, 4, 1, 0x3c1), BAD)
        self.poke_page(p, 0x200, bytes([64]))
        self.assertEqual(do("r", 0x11, 4, 1, 0x200), BAD)
        self.assertEqual(self.screen(), clean)
        # Another program still gets four places of its own.
        q = self.begin()
        for n in range(1, 5):
            self.assertEqual(self.do(q, "c", n, 0, 11, 80, 32, settle=0), OK)
        self.assertEqual(self.do(q, "c", 5, 0, 11, 80, 32), NO_ROOM)
        third = self.begin()
        self.assertEqual(self.do(third, "c", 1, 0, 11, 80, 32), NO_ROOM)
        # KView's own windows are not affected.
        self.e(b"w")
        self.e(pos=(470, 34), pressed=1, buttons=1)
        self.e(pos=(470, 34))
        self.assertEqual(self.kview("desk", 300)[12*18+12], 2)

    def page(self):
        return next(at for at in range(0, len(self.z.phys), 8192)
                    if self.z.phys[at:at+6] == b"KV01\x01\x00")

    def poke_page(self, pid, offset, data):
        """Find the shared page by its signature."""
        n = next(n for n in range(6) if self.used()[n] and self.owner(n) == pid)
        base = self.page()
        at = base + 0x800 + 0x400 * n + offset
        self.z.phys[at:at+len(data)] = data

    def test_program_that_does_not_read(self):
        p, q = self.begin(), self.begin()
        for pid, x in ((p, 20), (q, 260)):
            for n in (1, 2):
                self.do(pid, "c", n, x, 20 + 90 * (n - 1), 200, 80)
                self.do(pid, "s", n)
        self.log(p), self.log(q)
        self.poke(p, "mute", b"\1")
        # Far more changes than the ring holds. The desktop goes on.
        for _ in range(8):
            for y in (25, 115):
                self.e(pos=(200, y), pressed=1, buttons=1)
                self.e(pos=(200, y))
        self.run_ms(700)  # not a double click
        # Awake first: the simulated mouse is absent once its queue is empty.
        self.e(pos=(202, 115))
        self.e(pos=(200, 115), pressed=1, buttons=1, ready="ui_poll")
        self.e(pos=(220, 125), buttons=1, ready="ui_poll")
        self.e(pos=(220, 125))
        self.assertEqual(self.do(q, "s", 1), OK)
        self.assertEqual(self.do(q, "t", 1, text=b"alive"), OK)
        self.assertEqual(self.log(q)[-1], (FOCUS, 1, 1))
        base = self.page()
        n = next(n for n in range(6) if self.owner(n) == p)
        ring = self.z.phys[base+0x850+0x400*n:base+0x853+0x400*n]
        self.assertEqual(((ring[0] - ring[2]) & 255, ring[1]), (7, 1))
        # A command still gets its reply, in the eighth place.
        self.assertEqual(self.do(p, "s", 9), UNKNOWN)
        self.poke(p, "mute", b"\0")
        self.run_ms(500)
        log = self.log(p)
        moved = [x for x in log if x[0] == MOVED]
        self.assertEqual(len(moved), 1)
        self.assertEqual(moved[0][1:], (2, 40, 120))
        # The last word about each window is the truth.
        last = {x[1]: x[2] for x in log if x[0] == FOCUS}
        self.assertEqual(last, {1: 0, 2: 0})

    def test_panels_and_menus_hold_drawing_back(self):
        p = self.begin()
        self.do(p, "c", 1, 100, 40, 200, 80)
        self.e(b"s")  # Information
        panel = self.screen()
        self.poke(p, "a", b"\1\0")
        self.poke(p, "go", b"s")
        self.run_ms(500)
        self.assertEqual(self.peek(p, "go"), ord("s"))
        self.assertEqual(self.screen(), panel)
        self.e(b"\x1b")
        self.run_ms(400)
        self.assertEqual((self.peek(p, "go"), self.log(p)), (0, [(FOCUS, 1, 1)]))
        self.check_repaint()

    def test_reconnect_balance(self):
        audit = test_shm_app.TestShmIntegratedApps()
        memory = ProductionShellReplay.open(desktop.OLD, "konaos.bin", "konaos.map")
        p = self.begin()

        def books():
            """Pages, objects, views and channels of the whole system."""
            return (audit.ledger(memory, self.z), self.windows(), self.used(), self.screen())

        self.do(p, "d")
        first = books()
        for _ in range(12):
            self.assertEqual(self.do(p, "k", settle=30), 0)
            for n in range(1, 4):
                self.assertEqual(self.do(p, "c", n, 10 * n, 20, 100, 60, settle=0), OK)
                self.assertEqual(self.do(p, "s", n, settle=0), OK)
            self.assertEqual(self.do(p, "d"), 0)
        self.assertEqual(books(), first)

    def test_foreground_program_and_return(self):
        """Another program borrows the display. Windows and titles return."""
        p = self.begin()
        self.do(p, "c", 1, 100, 40, 200, 80)
        self.do(p, "t", 1, text=b"Still here")
        self.do(p, "s", 1)
        self.e(b"\t")
        self.run_ms(100)
        before = self.screen()
        self.log(p)
        # Plain Open: it hands the screen over, the program asks for its place
        # beside the desktop, and KView starts it once more.
        self.e(b"\r")
        self.run_ms(1500)
        self.assertEqual(sum(self.used()), 2)
        self.assertEqual(self.screen(), before)
        self.assertEqual(self.do(p, "s", 1), OK)
        self.assertEqual(self.log(p), [(FOCUS, 1, 1)])
        q = next(self.owner(n) for n in range(6) if self.used()[n] and self.owner(n) != p)
        self.assertEqual(self.do(q, "c", 1, 0, 11, 80, 32), OK)

    def test_leaving_the_desktop(self):
        """Escape ends KView. The programs notice and end, then the shell starts."""
        pids = [self.begin(), self.begin()]
        self.do(pids[0], "c", 1, 100, 40, 200, 80)
        self.z.hid.hid_queue.extend(b"\x1b")
        self.until(lambda: not any(self.state(p) for p in pids), 3000)
        # The shell takes the next slot of the ring, so look for any process.
        self.until(lambda: 4 in [self.state(p) for p in range(32)], 8000)
        self.assertEqual(bytes(self.z.sio_tx).count(b"boot: "), 1)
        # A new desktop publishes a new page for new programs.
        self.z.hid.hid_queue.extend(b"desktop\r")

        def pages():
            return {bytes(self.z.phys[at+6:at+11]) for at in range(0, len(self.z.phys), 8192)
                    if self.z.phys[at:at+6] == b"KV01\x01\x00"}
        old = pages()
        self.until(lambda: pages() - old, 8000)
        new, = pages() - old
        self.assertTrue(self.state(new[0]))

    def test_sdk_example(self):
        """The packaged example, opened with Enter like any program."""
        here = Path(__file__).resolve().parents[2] / "user/sdk/examples"
        kit = max((here.parents[2] / "build/sys").glob("kos-sdk-*/mk")).parent
        subprocess.run(["make", "-C", here, f"KOS_SDK_ROOT={kit}", "notes",
                        f"KOS_BUILD={USER.parent}"], check=True, stdout=subprocess.DEVNULL)
        self.d.start(0, files={"NOTES.EXE": (USER / "notes.exe").read_bytes()})
        self.z, self.r = self.d.z, self.d.r
        self.e(desktop.DOWN)
        clean = self.screen()
        self.e(b"\r")
        self.until(lambda: self.windows() == 2)
        self.run_ms(500)
        picture(self.screen(), "notes")
        arrow = bytes(self.z.vdp.vram[0x1f800:0x1f840])
        self.assertTrue(any(arrow))
        self.e(b"w")  # Tools is in front
        self.run_ms(300)
        self.assertEqual(self.windows(), 1)
        self.e(b"w")
        self.run_ms(300)
        self.assertEqual(self.windows(), 1)
        self.assertEqual(bytes(self.z.vdp.vram[0x1f800:0x1f840]), arrow)
        self.e(b"w")
        self.until(lambda: not self.windows())
        self.until(lambda: not any(self.state(p) for p in range(1, 32)))
        self.run_ms(300)
        self.assertEqual((self.screen(), sum(self.used())), (clean, 0))
        # KView collected the status, so its record is free again.
        self.assertEqual(self.kview("started", 40)[::5], bytes(8))

    def test_stack_room(self):
        """Every window overlaps the next one, the worst case of a repair."""
        base, top = 0xe000 - 1280, 0xe000
        page = self.r.process_bytes(self.z, 0, 21 + 6, 1)[0] << 13
        self.d.event(b"r")
        for a in range(base, self.z.sp - 4):
            self.z.phys[page + (a & 0x1fff)] = 0xa5
        pids = [self.begin(), self.begin()]
        for i, pid in enumerate(pids):
            for n in range(1, 5):
                k = 4 * i + n
                self.do(pid, "c", n, 12 * k, 11 + 8 * k, 200, 90, settle=0)
                self.do(pid, "s", n, settle=0)
        self.check_repaint()
        self.do(pids[0], "s", 1)
        self.do(pids[0], "x", 1)
        self.check_repaint()
        stack = self.z.phys[page + (base & 0x1fff):page + (top & 0x1fff or 0x2000)]
        free = next(i for i, b in enumerate(stack) if b != 0xa5)
        print("KView stack used", 1280 - free, "of 1280")
        self.assertGreater(free, 128)


if __name__ == "__main__":
    unittest.main()
