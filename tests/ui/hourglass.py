"""The hourglass from the start of a program until it shows something."""
import unittest

from tests.ui import terminal, widgets
from tests.ui.clients import OK

GLASS = bytes([255, 129, 129, 129, 66, 36])


class Hourglass(widgets.Widgets):
    def busy(self):
        v = self.z.vdp
        at = (v.regs[6] & 63) << 11
        return bytes(v.vram[at:at + len(GLASS)]) == GLASS

    def ready(self):
        self.until(lambda: any(self.used()), 8000)
        self.run_ms(500)
        self.assertFalse(self.busy())

    def test_until_the_window(self):
        self.ready()
        p = self.begin()
        self.assertTrue(self.busy())
        self.assertEqual(self.do(p, "c", 1, 60, 90, 300, 90), OK)
        self.assertTrue(self.busy())
        self.do(p, "s", 1)
        self.assertFalse(self.busy())

    def test_a_program_that_ends(self):
        self.ready()
        p = self.begin()
        self.assertTrue(self.busy())
        self.poke(p, "go", b"q")
        self.until(lambda: not self.state(p))
        self.run_ms(300)
        self.assertFalse(self.busy())

    def test_a_program_that_shows_nothing(self):
        self.ready()
        self.begin()
        self.run_ms(8000)
        self.assertTrue(self.busy())
        self.run_ms(3500)
        self.assertFalse(self.busy())

    def test_the_same_while_the_desktop_sleeps(self):
        """An IOC that reports the mouse, so nothing else wakes the desktop."""
        self.ready()
        self.z.hid.level = 77
        self.z.hid.mouse_mount()
        self.gesture = lambda at: terminal.Terminal.gesture(self, at)
        Hourglass.test_a_program_that_shows_nothing(self)

    def test_two_programs(self):
        """Only the later one ends it."""
        self.ready()
        p, q = self.begin(), self.begin()
        for one in (p, q):
            self.assertTrue(self.busy())
            self.assertEqual(self.do(one, "c", 1, 60, 90, 300, 90), OK)
            self.do(one, "s", 1)
        self.assertFalse(self.busy())


class NoProgram(widgets.Widgets):
    """A file that is none, and the shell below the menu bar."""
    busy = Hourglass.busy
    ready = Hourglass.ready

    def setUp(self):
        self.d = widgets.NewDesktop()
        self.d.start({"BAD.EXE": b"no program" * 60})
        self.z, self.r, self.e = self.d.z, self.d.r, self.d.event

    def tearDown(self):
        pass

    def test_a_bad_file(self):
        self.ready()
        for at in ((20, 5), (40, 27), (140, 27)):
            self.gesture(at)
        self.run_ms(3000)
        self.assertFalse(self.busy())

    def test_the_shell(self):
        self.ready()
        for at in (terminal.CUP, terminal.SHELL):
            self.gesture(at)
        self.until(lambda: self.z.phys[terminal.PLACE + 2], 3000)
        self.run_ms(150)
        self.assertTrue(self.busy())
        self.run_ms(1500)
        self.assertFalse(self.busy())
        # The pointer is still there, and so is the cursor of the shell.
        sprite = lambda n: terminal.Terminal.sprite(self, n)
        self.assertEqual((sprite(0), sprite(1)), (terminal.SHELL,) * 2)
        self.assertIsNotNone(sprite(2))
        self.z.hid.hid_queue.extend(b"exit\r")
        self.run_ms(1500)
        self.assertFalse(self.busy())


def load_tests(loader, tests, pattern):
    names = [(Hourglass, n) for n in ("test_until_the_window", "test_a_program_that_ends",
                                      "test_a_program_that_shows_nothing",
                                      "test_the_same_while_the_desktop_sleeps", "test_two_programs")]
    names += [(NoProgram, n) for n in ("test_a_bad_file", "test_the_shell")]
    return unittest.TestSuite(c(n) for c, n in names)
