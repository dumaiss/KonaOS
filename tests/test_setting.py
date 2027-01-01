"""Settings in flash page 3Eh (docs/settings.md): they survive a reset, a full
block and a power cut at any moment of a write."""

import unittest

from tests.test_loader import FLASH, PAGE
from tests.test_update import BUILD, UpdateTests as Update

AT = 0x3E * PAGE
BLOCK = 0x1000


def entry(name, value):
    data = bytes((len(name), len(value))) + name.encode() + value.encode()
    a, b = 0x5A, 0
    for byte in data:
        a = (a + byte) & 255
        b = (b + a) & 255
    return data + bytes((a, b))


def block(number, *pairs):
    data = b"KS" + bytes((number, number ^ 255)) + b"".join(entry(*p) for p in pairs)
    return data.ljust(BLOCK, b"\xFF")


def read(page):
    """The settings in a page, by the format alone."""
    best = None
    for at in (0, BLOCK):
        part = page[at:at + BLOCK]
        if part[:2] == b"KS" and part[2] ^ part[3] == 255:
            if best is None or (part[2] - best[2]) & 255 < 128:
                best = part
    values, at = {}, 4
    while best is not None and at + 6 <= BLOCK:
        n, v = best[at], best[at + 1]
        raw = best[at:at + n + v + 4]
        if not 1 <= n <= 15 or v > 64 or len(raw) != n + v + 4:
            break
        name, value = raw[2:2 + n].decode("latin-1"), raw[2 + n:2 + n + v].decode("latin-1")
        if entry(name, value) != raw:
            break
        values.pop(name, None)
        if v:
            values[name] = value
        at += len(raw)
    return values


class SettingTests(Update):
    # Only the helpers of the update tests are wanted here.
    test_kboot_and_reset = test_kflash = test_refusals = None
    test_scattered_pages_are_brought_together = None
    test_power_cut_is_repaired_by_the_monitor = None

    def start(self, page=b"", **options):
        flash = bytearray(self.full)
        flash[AT:AT + len(page)] = page
        options.setdefault("files", {})["KSET.EXE"] = (BUILD / "sys/user/kset.exe").read_bytes()
        z = self.board(flash=options.pop("flash", bytes(flash)), **options)
        self.r.run_to(z, "/> ")
        return z

    def page(self, z):
        return bytes(z.phys[AT:AT + PAGE])

    def kset(self, z, text=""):
        return self.line(z, "/fs/kset.exe " + text)

    def test_values_survive_a_reset(self):
        z = self.start()
        self.assertIn("no settings", self.kset(z))
        self.assertEqual(b"\xFF" * PAGE, self.page(z))
        self.kset(z, "mouse.speed 3")
        self.kset(z, "name Zephyr")
        begin = z.tstates
        self.kset(z, "mouse.speed 12")
        self.assertEqual({"mouse.speed": "12", "name": "Zephyr"}, read(self.page(z)))
        self.assertEqual(1, z.flash.erases)
        written = z.flash.programs
        self.kset(z, "mouse.speed 12")
        self.assertEqual(written, z.flash.programs)
        for bad in ("a.name.too.long.x 1", "x " + 65 * "v"):
            self.assertIn("up to 15", self.kset(z, bad))
        self.assertEqual(0, z.flash.faults)
        # Everything else in flash is as it was.
        self.assertEqual(self.full[:AT], bytes(z.phys[:AT]))
        self.assertEqual(self.full[AT + PAGE:], bytes(z.phys[AT + PAGE:FLASH]))

        z = self.start(flash=bytes(z.phys[:FLASH]))
        text = self.kset(z)
        self.assertIn("mouse.speed = 12", text)
        self.assertIn("name = Zephyr", text)
        self.assertIn("name = Zephyr", self.kset(z, "name"))
        self.kset(z, "-d name")
        self.assertIn("name is not set", self.kset(z, "name"))
        self.assertIn("it is not set", self.kset(z, "-d name"))
        self.assertEqual({"mouse.speed": "12"}, read(self.page(z)))

    def full_block(self):
        """A block with 30 bytes left, most of it old values."""
        pairs = [("keep%d" % n, "value %d" % n) for n in range(20)] + [("gone", "x"), ("gone", "")]
        while len(block(7, *pairs).rstrip(b"\xFF")) < BLOCK - 60:
            pairs.append(("count", "%032d" % len(pairs)))
        return block(7, *pairs)

    def test_a_full_block_moves(self):
        old = self.full_block()
        want = read(old.ljust(PAGE, b"\xFF"))
        for page in (old, block(6, ("stale", "1")) + old, block(200, ("stale", "1")) + old):
            z = self.start(page)
            begin = z.tstates
            self.kset(z, "count " + "z" * 60)
            self.assertEqual(dict(want, count="z" * 60), read(self.page(z)))
            self.assertEqual(1, z.flash.erases)
            print("setting: %.2f s with a full block" % ((z.tstates - begin) / 1e7))
            self.assertIn("keep19 = value 19", self.kset(z))

    def test_no_room(self):
        pairs = [("n%03d" % n, "v" * 60) for n in range(60)]
        page = block(1, *pairs)
        self.assertEqual(60, len(read(page)))
        z = self.start(page)
        self.assertIn("no room", self.kset(z, "more " + "w" * 60))
        self.assertEqual(0, z.flash.erases + z.flash.programs)
        # An old name can still change.
        self.kset(z, "n000 short")
        self.assertEqual(dict(pairs, n000="short"), read(self.page(z)))

    def test_damage_is_not_a_value(self):
        good = block(3, ("a", "1"), ("b", "2"))
        torn = bytearray(good)
        torn[4 + len(entry("a", "1")) + 3] = 0x30           # b's value
        z = self.start(bytes(torn))
        text = self.kset(z)
        self.assertIn("a = 1", text)
        self.assertNotIn("b =", text)
        self.kset(z, "c 3")
        self.assertEqual({"a": "1", "c": "3"}, read(self.page(z)))

    def cuts(self, page, line, before, after):
        z = self.start(page)
        since = len(z.glyphs)
        z.hid.hid_queue.extend(("/fs/kset.exe " + line + "\r").encode())
        count, seen = 0, set()
        end = z.tstates + 20 * 10_000_000
        while read(self.page(z)) != after:
            self.assertLess(z.tstates, end)
            z.run(400)
            if z.flash.erases or z.flash.programs:
                left = bytes(z.power_cut()[AT:AT + PAGE])
                values = read(left)
                self.assertIn(values, (before, after))
                count += 1
                seen.add(values == after)
        return count, left, z

    def test_power_cut_at_any_moment(self):
        page = block(1, ("a", "1"), ("b", "2"))
        count, _, z = self.cuts(page, "b other", {"a": "1", "b": "2"}, {"a": "1", "b": "other"})
        self.assertGreater(count, 20)
        self.assertEqual(0, z.flash.erases)
        old = self.full_block()
        want = read(old.ljust(PAGE, b"\xFF"))
        count, left, z = self.cuts(old, "count " + "z" * 60, want, dict(want, count="z" * 60))
        self.assertGreater(count, 100)
        self.assertEqual(1, z.flash.erases)

    def test_write_after_a_power_cut(self):
        """A machine that lost its power in the middle of an entry."""
        whole = block(1, ("a", "1"), ("b", "other"))
        at = whole.index(b"\x01\x05b")
        z = self.start(whole[:at] + b"\xFF\xFF\xFF" + whole[at + 3:])
        self.assertIn("a = 1", self.kset(z))
        self.kset(z, "b new")
        self.assertEqual({"a": "1", "b": "new"}, read(self.page(z)))

    def test_root(self):
        z = self.start()
        self.kset(z, "root shell")
        flash = bytes(z.phys[:FLASH])
        z = self.board(flash=flash)
        z.hid.hid_queue.clear()                 # nobody holds Escape
        self.r.run_to(z, "/> ")
        z = self.start(flash=flash)
        self.kset(z, "root desktop")
        z = self.board(flash=bytes(z.phys[:FLASH]))
        z.hid.hid_queue.clear()
        z.run(40_000_000)
        self.r.pump(z)
        self.assertNotIn("/> ", self.r.trace(z))

    def test_an_update_keeps_them(self):
        z = self.start(block(1, ("a", "1")))
        self.line(z, "/fs/kflash.exe /fs/new.img", "Y/N ")
        self.shell_again(z, self.agree(z))
        self.assertIn("a = 1", self.kset(z))
        self.assertEqual(self.new, bytes(z.phys[PAGE:PAGE + len(self.new)]))


del Update

if __name__ == "__main__":
    unittest.main()
