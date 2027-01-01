"""IOC firmware before level 77 does not report mouse activity. The desktop asks
for it: often while the mouse is in use, seldom while it is still."""
import unittest
from tests.ui import widgets
from tests.ui.clients import MS

MOUSE_READ = 0x12


class OldFirmware(unittest.TestCase):
    def setUp(self):
        self.d = widgets.NewDesktop()
        self.d.start({"WINDOW.EXE": b""})
        self.z = self.d.z
        self.z.hid.level = 76
        self.z.hid.mouse_mount()
        self.ms(6000)

    def ms(self, n):
        end = self.z.tstates + n * MS
        while self.z.tstates < end:
            self.z.run(2000)

    def reads(self, n, each=None):
        before = len([q for q in self.z.hid.requests if q[0] == MOUSE_READ])
        for _ in range(n // 20):
            if each:
                each()
            self.ms(20)
        return len([q for q in self.z.hid.requests if q[0] == MOUSE_READ]) - before

    def pointer(self, dx):
        """Time until the sprite follows a movement."""
        t = self.z.tstates
        before = len([q for q in self.z.hid.requests if q[0] == MOUSE_READ])
        self.z.hid.mouse_event(0, dx, 0)
        while len([q for q in self.z.hid.requests if q[0] == MOUSE_READ]) == before:
            self.z.run(1000)
        return (self.z.tstates - t) / MS

    def test_reads_follow_the_use(self):
        still = self.reads(2000)
        self.assertLessEqual(still, 36)         # 64 ms: 31
        self.assertGreater(still, 15)
        first = []
        for i in range(8):
            self.ms(1500 + 9 * i)
            first.append(self.pointer(3 if i & 1 else -3))
        self.assertLess(max(first), 85)
        move = [1]
        def wiggle():
            move[0] = -move[0]
            self.z.hid.mouse_event(0, 2 * move[0], 0)
        moving = self.reads(2000, wiggle)
        self.assertGreater(moving, 70)          # 19 ms and the read itself
        # A short rest keeps the fast rate.
        self.assertGreater(self.reads(300), 11)
        # A held button, for example before a drag, keeps it too.
        self.z.hid.mouse_event(1, 0, 0)
        self.ms(1000)
        self.assertGreater(self.reads(1000), 34)
        self.z.hid.mouse_event(0, 0, 0)
        self.ms(1500)
        self.assertLessEqual(self.reads(1000), 19)
        print("still %d/s, moving %d/s, first movement after %.0f ms at most" %
              (still / 2, moving / 2, max(first)))


def load_tests(loader, tests, pattern):
    return loader.loadTestsFromTestCase(OldFirmware)


if __name__ == "__main__":
    unittest.main()
