"""Mapped, unmodified root of the earlier KView. All file, key and mouse input uses the board peers."""
from pathlib import Path
import unittest

from tests.test_gfx import g6_text_row4, load_font4
from replay import ProductionConsoleReplay, read_symbols, STEP_LIMIT, romfspack, splice_store

ROOT = Path(__file__).resolve().parents[2]
# These checks belong to the earlier desktop. See tests/README.md.
OLD = "build/old"
USER = ROOT / OLD / "sys/kview/user"
DOWN = b"\x1b[B"


class Desktop(unittest.TestCase):
    """Wait at permanent input boundaries using the PID, mapped page and linked bytes."""

    def start(self, count, extra=None, *, files=None, ready="desk_wait"):
        self.r = ProductionConsoleReplay.open(OLD, "konaos.bin")
        self.exe = (USER / "kview.exe").read_bytes()
        self.assertEqual(self.r.romfs_entries()["kview.exe"]["payload"], self.exe)
        self.symbols = read_symbols(USER / "kview/kview.map")
        if extra:
            store_files = [(name.encode(), row["flags"], row["payload"])
                           for name, row in self.r.romfs_entries().items()]
            for name in extra:
                store_files.append((name.encode(), store_files[-1][1], b"test"))
            store = romfspack.build_image(store_files, self.r.geometry())
            self.r.image = splice_store(self.r.image, store)
        self.z = z = self.r.make_cpu(True, files or {})
        for i in range(count):
            z.hid.fs2_add(f"ROW{i:02}.TXT", b"one")
        z.vdp.frame_period = 166667
        z.vdp.duration_model = True
        self.x, self.y = 256, 106
        self.reach(ready)
        # KView starts with no open directories. Use actual System and
        # Card tile presses to establish slots 0 and 1 for these checks.
        for y in (70, 34):
            self.event(pos=(470, y), pressed=1, buttons=1)
            self.event(pos=(470, y))

    def data(self, addr, n):
        return bytes(self.z.rd(addr+i) for i in range(n))

    def root(self):
        """The slot of the desktop: zero after a reset, any other later."""
        for pid in range(32):
            row = self.r.process_bytes(self.z, pid, 49, 5)
            if row[0] and row[2] & 1:
                return pid
        return None

    def reach(self, label):
        r, z = self.r, self.z
        at = self.symbols["_" + label]
        offset = int.from_bytes(self.exe[24:28], "little") + at - 256
        code = self.exe[offset:offset+8]
        self.assertEqual(len(code), 8)

        def hit(_):
            if (z.mapper.map_enable and z.mapper.dat_bank == 1 and
                    r.read(z, "_process_running_pid") == self.root() and
                    z.mapper.entries[8] == r.process_bytes(z, self.root(), 21, 1)[0] and
                    self.data(at, 8) == code):
                return True
        z.step()
        self.assertIsNotNone(r.drive(z, STEP_LIMIT, {at}, hit),
                             (label, bytes(z.sio_tx)[-100:]))

    def event(self, key=b"", pos=None, wheel=0, pressed=0, buttons=0, ready="desk_wait"):
        if pos:
            x, y = pos
            self.z.hid.mouse_reports.append((3, buttons, pressed, x-self.x, y-self.y, wheel))
            self.x, self.y = pos
        self.z.hid.hid_queue.extend(key)
        self.reach(ready)
        return bytes(self.z.vdp.vram[:212*256])

    def slot(self, i):
        # Seven scalar bytes, 128-byte path and 65 complete namespace records.
        return self.data(self.symbols["_view"] + i * 1955, 1955)

    def check_text(self, x, y, text, fg=0, bg=3):
        font = load_font4()
        expected = b"".join(g6_text_row4(font, ord(c), row, fg, bg)
                            for row in range(6) for c in text)
        self.assertEqual(self.area(x, y, 4*len(text), 6), expected)

    def test_capacity(self):
        for n in (33, 0, 32, 64, 65):
            with self.subTest(entries=n):
                self.start(n)
                # Inspect the list output itself, independently of the new struct stride.
                batch = self.data(self.symbols["_view"], 3910)
                self.assertIn(b"/fs\0", batch)
                i = batch.index(b"/fs\0") - 7
                self.assertEqual(batch[i+4], n if n <= 64 else 0)
                self.assertEqual(batch[i+2], 255)
                if n in (0, 65):
                    msg = "Empty" if not n else "More than 64 entries"
                    self.check_text(232, 26, msg)
                    self.event(b"l")
                    self.check_text(232, 26, msg)
                    self.event(DOWN)
                    self.assertEqual(self.slot(1)[2], 255)
                if n <= 64 and n:
                    self.assertIn(f"ROW{n-1:02}.TXT".encode(), self.slot(1))

    def area(self, x, y, width, height):
        ram = self.z.vdp.vram
        return b"".join(ram[i:i+width//2] for i in
                        range(y*256+x//2, (y+height)*256+x//2, 256))

    def test_full_icons_and_card_list(self):
        self.start(64)
        e = self.event
        e(b"f")
        artwork = self.area(0, 212, 512, 44)
        left = self.area(0, 336, 256, 144)
        # Distinct labels in all 64 cells, including indices 0 and 32.
        icons = [self.area(256+64*(i//16), 336+9*(i%16), 48, 9) for i in range(64)]
        self.assertEqual(len(set(icons)), 64)
        for first in (0, 8, 16, 8, 0):
            if first != self.slot(1)[1]:
                e(pos=(140, 84), wheel=1 if self.slot(1)[1] > first else -1)
            self.assertEqual(self.slot(1)[1], first)
            for i in range(48):
                self.assertEqual(self.area(4+i%8*50, 41+i//8*27, 48, 9), icons[i+first])
        e(b"l")
        for first in (0, 15, 16, 31, 32, 0, 32, 44, 43, 11, 0):
            delta = self.slot(1)[1] - first
            if delta:
                e(pos=(130, 66), wheel=delta)
            self.assertEqual(self.slot(1)[1], first)
            for row in range(20):
                i = row + first
                expected = self.area(256+64*(i//16), 336+9*(i%16), 64, 9)
                self.assertEqual(self.area(4, 23+9*row, 64, 9), expected)
                self.assertEqual(self.area(2, 23+9*row, 2, 9), b"\x33" * 9)
                self.assertEqual(self.area(20, 23+9*row, 48, 9), icons[i])
        e(b"i")
        self.assertEqual(self.area(0, 336, 256, 144), left)
        self.assertEqual(self.area(0, 212, 512, 44), artwork)
        e(pos=(202, 91), wheel=-99)
        e(pos=(380, 162), pressed=1)
        self.assertEqual(self.slot(1)[1:3], bytes([16, 63]))
        selected = e(b"r")
        for _ in range(2):
            e(b"f")
            e(b"f")
            self.assertEqual(e(pos=(120, 83), wheel=-50), selected)
        e(b"l")
        self.assertEqual(self.slot(1)[1:3], bytes([44, 63]))
        shifted = e(pos=(130, 88), wheel=1)
        self.assertEqual(self.area(2, 23+19*9, 2, 9), b"\x33" * 9)
        self.assertEqual(shifted, e(b"r"))
        e(pos=(120, 120), wheel=-1)
        self.assertEqual(self.area(2, 23+19*9, 2, 9), bytes(9))

    def test_overlap_and_refresh_identity(self):
        self.start(64)
        e = self.event
        e(b"\t")
        e(b"w")
        e(b"n")
        self.assertEqual(self.slot(0)[4], 64)
        self.assertEqual(self.slot(1)[4], 64)
        # The normal windows start side by side. Drag the copy over
        # the card and select its first list row before scrolling behind it.
        e(b"l")
        e(pos=(102, 18), pressed=1, buttons=1, ready="ui_poll")
        e(pos=(164, 43))
        e(pos=(96, 54), pressed=1)
        front = self.area(64, 38, 220, 98)
        e(pos=(310, 98), wheel=-50)
        self.assertEqual(self.slot(1)[1], 52)
        self.assertEqual(self.area(64, 38, 220, 98), front)
        e(DOWN)
        self.assertEqual(self.slot(0)[2], 1)
        self.assertEqual(self.slot(1)[2], 255)
        e(b"\t")
        front = self.area(226, 13, 220, 98)
        e(pos=(104, 70), wheel=-32)
        self.assertEqual(self.area(66, 59, 2, 9), b"\x33" * 9)
        e(pos=(104, 70), wheel=32)
        self.assertEqual(self.area(66, 59, 2, 9), bytes(9))
        self.assertEqual(self.area(226, 13, 220, 98), front)
        e(pos=(398, 86), pressed=1)
        self.assertEqual(self.slot(1)[2], 63)
        # Rear scrolling preserves selection as it leaves and re-enters the viewport.
        e(b"\t")
        e(pos=(312, 98), wheel=1)
        self.assertEqual(self.slot(1)[1:3], bytes([48, 63]))
        restored = e(pos=(312, 98), wheel=-1)
        self.check_text(380, 98, "ROW63.TXT", 3, 0)
        self.assertEqual(restored, e(b"r"))
        e(b"\t")
        old = self.z.hid.fs2_files.pop(("ROW00.TXT",))
        self.z.hid.fs2_add("ZZZ.TXT", old)
        self.z.hid.fs2_bump_generation()
        e(b"r")
        self.assertEqual(self.slot(1)[2], 62)
        self.z.hid.fs2_files.pop(("ROW63.TXT",))
        self.z.hid.fs2_bump_generation()
        e(b"r")
        self.assertEqual(self.slot(1)[2], 255)

    def test_last_program_in_both_layouts(self):
        self.start(63)
        z, e = self.z, self.event
        z.hid.fs2_add("ZZEND.EXE", (ROOT / OLD / "sys/modules/shell.exe").read_bytes())
        z.hid.fs2_add("ROW00.TXT", directory=True)
        z.hid.fs2_files.pop(("ROW00.TXT",))
        z.hid.fs2_bump_generation()
        e(b"r")
        self.assertEqual(self.slot(1)[138], 32)
        self.assertEqual(self.slot(1)[138+28*63], 64)
        e(b"\t")
        e(b"w")
        e(b"n")
        e(b"\t")
        self.assertEqual([self.slot(i)[4] for i in range(2)], [64, 64])
        e(b"f")
        e(pos=(192, 96), wheel=-2)
        expected = e(pos=(380, 162), pressed=1)
        for layout in ("icons", "list"):
            if layout == "list":
                expected = e(b"l")
            self.assertEqual(self.slot(1)[2], 63)
            since = len(z.glyphs)
            z.hid.hid_queue.append(13)
            self.r.run_to(z, "/> ", since=since)
            if self.r.read(z, "_process_running_pid") == 255:
                self.assertEqual(self.r.process_bytes(z, 1, 49, 1), b"\4")
                self.assertEqual(self.r.process_bytes(z, 1, 64, 1), b"\3")
            else:
                self.assertEqual(self.r.read(z, "_process_running_pid"), 1)
            self.assertEqual(e(b"exit\r"), expected)
            self.assertEqual(self.slot(1)[2], 63)
            self.assertFalse(z.vdp.protocol_errors)

    def test_full_system_name_and_icon_ellipsis(self):
        name = "example-long-record.exe"
        self.start(1, extra=[name])
        e = self.event
        e(b"\t")
        e(b"f")
        names = self.slot(0)
        idx = next(i for i in range(names[4])
                   if names[139+28*i:163+28*i].rstrip(b"\0") == name.encode())
        self.check_text(20, 24+9*idx, name)
        e(b"i")
        self.check_text(4+50*(idx%8), 42+27*(idx//8), name[:9]+"...")
        self.assertEqual(self.area(64*(idx//16)+36, 336+9*(idx%16), 28, 9),
                         bytes([0x33]) * (14*9))
        e(b"l")
        self.check_text(20, 24+9*idx, name)

    def test_cyclic_system_list(self):
        self.start(1, extra=[f"record-number-{i:02}.exe" for i in range(46)])
        self.event(b"\t")
        self.event(b"f")
        slot = self.slot(0)
        self.assertEqual(slot[4], 64)
        for first in (15, 16, 31, 32, 0, 44, 12, 0):
            self.event(pos=(130, 66), wheel=self.slot(0)[1]-first)
            self.assertEqual(self.slot(0)[1], first)
            for row in range(20):
                i = first+row
                text = slot[139+28*i:163+28*i].rstrip(b"\0").decode()
                self.check_text(20, 24+9*row, text)
                self.assertEqual(self.area(2, 23+9*row, 110, 9),
                                 self.area(128*((i//16)%2), 336+9*(i%16), 110, 9))
