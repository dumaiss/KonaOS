"""The clipboard: fields of the desktop, and programs. See widgets.py."""
import unittest

from tests.ui import widgets
from tests.ui.clients import OK, picture
from tests.ui.widgets import CHANGED, FOCUSED, MENU, ON, ROOT, WIDGET, rec

INPUT = 5
ALL, COPY, PASTE, CUT = b"\x01", b"\x03", b"\x16", b"\x18"
HOME, LEFT = b"\x1b[H", b"\x1b[D"
NOENT, NOSPC, STALE = -5, -6, -0x15
MOST = 8176


class Clip(widgets.Widgets):
    def tearDown(self):
        if self.d.root() == 0:
            super().tearDown()

    def fields(self, p, first=b"one two", second=b"", room=20):
        """Two fields. The letters of the first start at x=74."""
        self.assertEqual(self.do(p, "c", 1, 60, 30, 240, 80), OK)
        text = b"\0" + first.ljust(room + 1, b"\0") + second.ljust(room + 1, b"\0")
        self.assertEqual(self.widgets(p, 1, [
            rec(1, INPUT, ROOT, ON | FOCUSED, 8, 8, 128, 12, 0, 1, room, 0),
            rec(2, INPUT, ROOT, ON, 8, 30, 128, 12, 0, 2 + room, room, 0)], text), (OK, 0))
        self.do(p, "s", 1)
        self.log(p)

    def keys(self, *all):
        for k in all:
            self.e(k)
        self.run_ms(200)

    def text(self, p, id):
        status, n = self.raw(p, 0x23, 1, id, 0xe0, 40)
        self.assertEqual(status, OK)
        c = next(c for c in range(6) if self.used()[c] and self.owner(c) == p)
        at = self.page() + 0x800 + 0x400 * c + 0xe0
        return bytes(self.z.phys[at:at + n])

    def clip(self, p):
        """What a program reads from the clipboard."""
        n = self.do(p, "l")
        self.assertEqual(self.do(p, "g", 0, 79), min(n, 79))
        return bytes(self.z.phys[self.at(p, "text"):][:n])

    def at_letter(self, n, field=0):
        return 74 + 6 * n, 42 + 14 + 22 * field

    # --- fields
    def test_keys(self):
        p = self.begin()
        self.fields(p)
        self.keys(COPY)
        self.assertEqual(self.do(p, "l"), 0)
        self.keys(PASTE)
        self.assertEqual(self.log(p), [])
        self.keys(ALL, COPY)
        self.assertEqual((self.clip(p), self.log(p)), (b"one two", []))
        self.check_repaint()
        self.keys(b"\t", PASTE, PASTE)
        self.assertEqual(self.text(p, 2), b"one twoone two")
        # The first event says that the other field is left.
        self.assertEqual([w[2:4] for w in self.log(p) if w[0] == WIDGET][1:],
                         [(2 | CHANGED << 8, 7), (2 | CHANGED << 8, 14)])
        # As much as there is room for, and then nothing.
        self.keys(PASTE, PASTE)
        self.assertEqual(self.text(p, 2), b"one twoone twoone tw")
        self.assertEqual(self.clip(p), b"one two")
        # Cut, and paste in the middle.
        self.keys(ALL, CUT)
        self.assertEqual((self.text(p, 2), self.clip(p)), (b"", b"one twoone twoone tw"))
        self.assertEqual(self.do(p, "w", 0, 2, text=b"xy"), OK)
        self.keys(b"abc", LEFT, PASTE)
        self.assertEqual(self.text(p, 2), b"abxyc")
        self.check_repaint()

    def test_mouse(self):
        p = self.begin()
        self.fields(p, b"one two three")
        self.gesture(self.at_letter(4), self.at_letter(7))
        picture(self.screen(), "selection")
        self.check_repaint()
        self.keys(COPY)
        self.assertEqual(self.clip(p), b"two")
        # The other way round, then a letter replaces it.
        self.gesture(self.at_letter(7), self.at_letter(3))
        self.keys(CUT)
        self.assertEqual((self.text(p, 1), self.clip(p)), (b"one three", b" two"))
        self.gesture(self.at_letter(0), self.at_letter(3))
        self.keys(b"1")
        self.assertEqual(self.text(p, 1), b"1 three")
        self.gesture(self.at_letter(2), self.at_letter(15))
        self.keys(PASTE)
        self.assertEqual(self.text(p, 1), b"1  two")
        # A press without a drag selects nothing. An arrow ends a selection.
        self.gesture(self.at_letter(2))
        self.keys(CUT)
        self.gesture(self.at_letter(0), self.at_letter(3))
        self.keys(LEFT, CUT)
        self.assertEqual((self.text(p, 1), self.clip(p)), (b"1  two", b" two"))
        # A selection belongs to one field.
        self.gesture(self.at_letter(0), self.at_letter(3))
        self.gesture(self.at_letter(0, 1))
        self.keys(PASTE, CUT)
        self.assertEqual((self.text(p, 1), self.text(p, 2)), (b"1  two", b" two"))
        self.check_repaint()

    def test_menu(self):
        """The right button in a field: cut, copy, paste, select all."""
        p = self.begin()
        self.fields(p)
        self.gesture(self.at_letter(4), self.at_letter(7))
        x, y = self.at_letter(2)
        def use(line, x=x, y=y):
            self.gesture((x, y), button=2)
            picture(self.screen(), "context-field")
            self.gesture((x + 30, y + 8 + 10 * line))
        use(1)
        self.assertEqual((self.text(p, 1), self.clip(p)), (b"one two", b"two"))
        use(0)
        self.assertEqual(self.text(p, 1), b"one ")
        use(2, *self.at_letter(0, 1))
        self.assertEqual(self.text(p, 2), b"two")
        # Below the rule.
        x, y = self.at_letter(0, 1)
        self.gesture((x, y), button=2)
        self.gesture((x + 30, y + 43))
        self.keys(b"z")
        self.assertEqual(self.text(p, 2), b"z")
        self.check_repaint()

    def test_long_text(self):
        """A text that is wider than its field."""
        p = self.begin()
        letters = b"abcdefghijklmnopqrstuvwxyz0123456789"
        self.fields(p, letters, room=40)
        self.keys(b"\x1b[F")
        self.gesture(self.at_letter(12), (62, 56), (60, 56), (50, 56))
        self.check_repaint()
        self.keys(CUT)
        cut = self.clip(p)
        self.assertGreater(len(cut), 11)
        self.assertEqual(self.text(p, 1), letters.replace(cut, b""))
        self.check_repaint()

    def test_only_a_line(self):
        """A field takes the first line, and nothing that is no letter."""
        p = self.begin()
        self.fields(p, b"")
        for text, kept in ((b"first\nsecond", b"first"), (b"\nsecond", b""), (b"a\tb", b"a"),
                           (b"caf\x82", b"caf\x82")):
            self.assertEqual(self.do(p, "w", 0, len(text), text=text), OK)
            self.keys(ALL, b"\x7f", PASTE)
            self.assertEqual(self.text(p, 1), kept)

    def test_menu_with_the_same_keys(self):
        p = self.begin()
        self.fields(p)
        block = b"\1Edit\0\1" + self.item(3, b"Copy", key=3)
        self.assertEqual(self.raw(p, 0x28, 1, 0xe0, len(block), data=block)[0], OK)
        self.keys(ALL, COPY)
        self.assertEqual((self.clip(p), self.log(p)), (b"one two", []))
        # Without a field the program gets the command.
        self.assertEqual(self.widgets(p, 1, [rec(1, widgets.LABEL, ROOT, ON, 8, 8, 40, 8)]), (OK, 0))
        self.keys(COPY)
        self.assertEqual([w for w in self.log(p) if w[0] == MENU], [(MENU, 1, 3)])

    def test_shortcuts(self):
        """In a later menu, behind rules, and not in a gray line."""
        p = self.begin()
        self.assertEqual(self.do(p, "c", 1, 60, 30, 240, 80), OK)
        self.do(p, "s", 1)
        block = (b"\2File\0\4" + self.item(3, b"None") + b"\0\0" + self.item(4, b"Gray", flags=1, key=11) +
                 self.item(5, b"Find", key=6) + b"Edit\0\3\0\0" + self.item(0x107, b"Same", key=11) +
                 self.item(8, b"Help", key=289))
        self.assertEqual(self.raw(p, 0x28, 1, 0xe0, len(block), data=block)[0], OK)
        self.run_ms(100)
        self.log(p)
        for key, command in ((b"\6", 5), (b"\x0b", 0x107), (b"\x1bOP", 8)):
            self.keys(key)
            self.assertEqual(self.log(p), [(MENU, 1, command)])
        self.keys(b"k")
        self.assertEqual([w[0] for w in self.log(p)], [widgets.KEY])

    # --- programs
    def test_programs(self):
        p, q = self.begin(), self.begin()
        free = self.r.read(self.z, "_kos_page_free")
        self.assertEqual(self.clip(p), b"")
        self.assertEqual(self.do(p, "w", 0, 5, text=b"Hello"), OK)
        self.assertEqual(self.do(p, "w", 5, 6, text=b" there"), OK)
        self.assertEqual(self.clip(q), b"Hello there")
        self.assertEqual((self.do(q, "g", 6, 3), self.do(q, "g", 11, 9), self.do(q, "g", 9000, 9)),
                         (3, 0, 0))
        # Somebody else has written in between.
        self.assertEqual(self.do(q, "w", 0, 2, text=b"Me"), OK)
        self.assertEqual(self.do(p, "w", 11, 1, text=b"!"), STALE)
        self.assertEqual(self.clip(p), b"Me")
        for at, n in ((0, MOST + 1), (MOST, 1), (2, MOST), (65535, 2)):
            self.assertEqual(self.do(p, "w", at, n), NOSPC)
        self.assertEqual(self.do(p, "l"), 2)
        for at in range(0, MOST, 73):
            self.assertEqual(self.do(p, "w", at, min(73, MOST - at), text=b"%-73d" % at, settle=0), OK)
        self.assertEqual(self.do(q, "l"), MOST)
        self.assertEqual(self.do(q, "g", 7300, 4), 4)
        self.assertEqual(bytes(self.z.phys[self.at(q, "text"):][:4]), b"7300")
        self.assertEqual(self.r.read(self.z, "_kos_page_free"), free)
        # The text stays when its program ends.
        self.assertEqual(self.do(p, "w", 0, 4, text=b"Left"), OK)
        self.poke(p, "go", b"q")
        self.until(lambda: not self.state(p))
        self.assertEqual(self.clip(q), b"Left")

    def test_without_a_desktop(self):
        p = self.begin()
        self.assertEqual(self.do(p, "w", 0, 4, text=b"Text"), OK)
        self.poke(p, "late", (156).to_bytes(2, "little"))
        self.poke(p, "a", bytes(14) + b"\x63\0")
        # With a program open the desktop asks. Enter is Cancel.
        for keys in (b"\x1b", b"\r"):
            self.z.hid.hid_queue.extend(keys)
            self.run_ms(700)
        self.assertNotIn(b"kview.exe exit", bytes(self.z.sio_tx))
        self.z.hid.hid_queue.extend(b"\x1b")
        self.run_ms(700)
        self.assertNotIn(b"kview.exe exit", bytes(self.z.sio_tx))
        self.z.hid.hid_queue.extend(b"\t\r")
        self.until(lambda: self.peek(p, "value", 2), 3000)
        self.assertEqual(self.peek(p, "value", 2) - 65536, NOENT)


def load_tests(loader, tests, pattern):
    return unittest.TestSuite(Clip(name) for name in Clip.__dict__ if name.startswith("test_"))


if __name__ == "__main__":
    unittest.main()
