"""Mapped KView workflow through its input peers and the real SDK/IOCFAT path."""
import unittest

from tests import test_shm_app
from tests.test_gfx import g6_text_row, load_font
from tests.test_production_shell import ProductionShellReplay
from tests.ui import desktop

ENTER = b"\r"
ESC = b"\x1b"
LEFT = b"\x1b[D"
RIGHT = b"\x1b[C"
PAYLOAD = bytes((i * 23 + i // 17) & 255 for i in range(2201))


class Workflows(unittest.TestCase):
    def start(self, files):
        self.d = desktop.Desktop()
        self.d.start(0, files=files)
        self.h = self.d.z.hid
        self.audit = test_shm_app.TestShmIntegratedApps()
        self.memory = ProductionShellReplay.open(desktop.OLD, "konaos.bin", "konaos.map")
        self.before = self.audit.ledger(self.memory, self.d.z)

    def key(self, key):
        return self.d.event(key)

    def name(self, text):
        for char in b"\x08" * 12 + text:
            self.key(bytes([char]))
        self.key(ENTER)

    def selected(self, slot=1):
        body = self.d.slot(slot)
        row = body[2]
        if row == 255:
            return None
        return body[139+28*row:163+28*row].split(b"\0", 1)[0]

    def listed(self, slot=1):
        body = self.d.slot(slot)
        return [body[139+28*i:163+28*i].split(b"\0", 1)[0] for i in range(body[4])]

    def select(self, name):
        if self.selected() is None:
            self.key(desktop.DOWN)
        listed = self.listed()
        current, target = listed.index(self.selected()), listed.index(name)
        key = LEFT if target < current else RIGHT
        for _ in range(abs(target - current)):
            self.key(key)
        self.assertEqual(self.selected(), name)

    def restored(self):
        self.assertFalse(any(self.h.fs2_slots))
        self.assertFalse(self.d.z.vdp.protocol_errors)
        self.audit.assert_restored(self.memory, self.d.z, self.before)

    def check_panel_text(self, text, y):
        font=load_font()
        pixels=b"".join(g6_text_row(font,ord(c),row,0,3) for row in range(8) for c in text)
        self.assertEqual(self.d.area(112,y,len(text)*6,8),pixels)

    def test_create_rename_delete_and_refresh_identity(self):
        self.start({"B.TXT": PAYLOAD, "C.TXT": b"different"})
        self.key(desktop.DOWN)
        self.assertEqual(self.selected(), b"B.TXT")
        self.key(b"g")
        self.name(b"a")
        self.assertIn(("A",), self.h.fs2_dirs)
        self.assertIn(b"A", self.listed())
        self.assertEqual(self.selected(), b"B.TXT")
        self.key(b"e")
        self.name(b"z.txt")
        self.assertNotIn(("B.TXT",), self.h.fs2_files)
        self.assertEqual(self.h.fs2_files[("Z.TXT",)], PAYLOAD)
        self.assertIn(b"Z.TXT", self.listed())
        self.assertIsNone(self.selected())
        self.key(desktop.DOWN)
        self.assertEqual(self.selected(), b"A")
        self.key(b"e")
        self.name(b"FOLDER")
        self.assertIn(("FOLDER",), self.h.fs2_dirs)
        self.assertNotIn(("A",), self.h.fs2_dirs)
        self.select(b"FOLDER")
        self.key(b"d")
        self.key(ESC)
        self.assertIn(("FOLDER",), self.h.fs2_dirs)
        self.key(b"d")
        self.key(b"y")
        self.assertNotIn(("FOLDER",), self.h.fs2_dirs)
        self.assertNotIn(b"FOLDER", self.listed())
        self.assertIsNone(self.selected())
        self.restored()

    def test_refuse_same_duplicate_and_nonempty(self):
        self.start({"A.TXT": PAYLOAD, "B.TXT": b"protected", "BOX/KEPT.TXT": b"inside"})
        self.key(desktop.DOWN)
        self.assertEqual(self.selected(), b"A.TXT")
        for cmd, name in ((b"c", b"a.txt"), (b"c", b"B.TXT"), (b"e", b"B.TXT")):
            with self.subTest(cmd=cmd, name=name):
                self.key(cmd)
                self.name(name)
                self.assertEqual(self.h.fs2_files[("A.TXT",)], PAYLOAD)
                self.assertEqual(self.h.fs2_files[("B.TXT",)], b"protected")
                self.key(ESC)
        self.select(b"BOX")
        self.key(b"d")
        self.key(b"y")
        self.assertIn(("BOX",), self.h.fs2_dirs)
        self.assertEqual(self.h.fs2_files[("BOX", "KEPT.TXT")], b"inside")
        self.restored()

    def test_confirm_disarms_combined_press_and_detects_kind_replacement(self):
        self.start({"BOX/SENTINEL": b"temporary"})
        self.h.fs2_files.pop(("BOX", "SENTINEL"))
        self.select(b"BOX")
        first = self.h.fs2_counts.copy()
        self.key(b"d")
        # Both buttons on one sample cannot affirm the focused action.
        self.d.event(pos=(256, 129), pressed=3, buttons=3)
        self.d.event(pos=(256, 129))
        self.assertIn(("BOX",), self.h.fs2_dirs)
        self.key(b"d")
        # Change the fixture after the affirmative question has appeared.
        # Keep the generation unchanged to distinguish the fresh kind check.
        self.h.fs2_dirs.remove(("BOX",))
        self.h.fs2_add("BOX", b"new regular file")
        self.key(ENTER)
        self.key(b"y")
        self.assertEqual(self.h.fs2_files[("BOX",)], b"new regular file")
        for op in (self.h.CMD_FS2_UNLINK, self.h.CMD_FS2_RMDIR):
            self.assertEqual(self.h.fs2_counts[op], first[op])
        self.restored()

    def test_system_and_read_only_card_refuse_writes(self):
        self.start({"A.TXT": PAYLOAD})
        self.key(b"\t")
        self.key(desktop.DOWN)
        first = self.h.fs2_counts.copy()
        for command in (b"d", b"e", b"g"):
            self.key(command)
        for op in (self.h.CMD_FS2_MKDIR, self.h.CMD_FS2_RENAME,
                   self.h.CMD_FS2_UNLINK, self.h.CMD_FS2_RMDIR):
            self.assertEqual(self.h.fs2_counts[op], first[op])
        self.key(b"\t")
        self.h.fs2_read_only = True
        self.select(b"A.TXT")
        self.key(b"c")
        self.name(b"OUT.TXT")
        self.assertNotIn(("OUT.TXT",), self.h.fs2_files)
        self.assertEqual(self.h.fs2_files[("A.TXT",)], PAYLOAD)
        self.restored()

    def test_information_and_explicit_file_delete(self):
        self.start({"A.TXT": PAYLOAD, "KEEP.TXT": b"protected"})
        self.select(b"A.TXT")
        self.key(b"s")
        self.d.check_text(112,88,"/fs/A.TXT")
        self.check_panel_text(f"Size {len(PAYLOAD):08X}h bytes",111)
        self.key(ENTER)
        self.key(b"d")
        self.key(ENTER)
        self.assertEqual(self.h.fs2_files[("A.TXT",)],PAYLOAD)
        self.key(b"y")
        self.assertNotIn(("A.TXT",),self.h.fs2_files)
        self.assertEqual(self.h.fs2_files[("KEEP.TXT",)],b"protected")
        self.restored()

    def test_definitive_rename_refusal_keeps_editable_draft(self):
        self.start({"A.TXT": PAYLOAD, "B.TXT": b"protected"})
        self.select(b"A.TXT")
        self.key(b"e")
        self.name(b"B.TXT")
        self.check_panel_text("B.TXT",109)
        self.assertEqual(self.h.fs2_files[("A.TXT",)],PAYLOAD)
        self.assertEqual(self.h.fs2_files[("B.TXT",)],b"protected")
        self.assertNotIn(("B.TXN",),self.h.fs2_files)
        self.key(b"\x08")
        self.key(b"n")
        self.key(ENTER)
        self.assertEqual(self.h.fs2_files[("B.TXN",)],PAYLOAD)
        self.assertNotIn(("A.TXT",),self.h.fs2_files)
        self.assertEqual(self.h.fs2_files[("B.TXT",)],b"protected")
        self.restored()

    def test_directory_rename_rebases_only_acknowledged_descendant(self):
        for case in ("descendant", "sibling", "uncertain"):
            with self.subTest(case=case):
                self.start({"BOX/INNER/KEEP.TXT": PAYLOAD, "BOX2/INNER/KEEP.TXT": b"sibling"})
                self.key(b"\t")
                self.key(b"w")
                opened=b"BOX2" if case=="sibling" else b"BOX"
                self.select(opened)
                self.key(b"n")
                self.key(desktop.DOWN)
                self.key(ENTER)
                self.key(desktop.DOWN)
                self.assertEqual(self.selected(0),b"KEEP.TXT")
                self.assertEqual(self.d.slot(0)[7:135].split(b"\0",1)[0],b"/fs/"+opened+b"/INNER")
                self.key(b"\t")
                self.select(b"BOX")
                self.install_directory_rename(case=="uncertain")
                self.key(b"e")
                self.name(b"NEW")
                expected=b"BOX2" if case=="sibling" else (b"BOX" if case=="uncertain" else b"NEW")
                self.assertEqual(self.d.slot(0)[7:135].split(b"\0",1)[0],b"/fs/"+expected+b"/INNER")
                self.assertEqual(self.selected(0),None if case=="uncertain" else b"KEEP.TXT")
                self.assertEqual(self.h.fs2_files[("NEW","INNER","KEEP.TXT")],PAYLOAD)
                self.assertEqual(self.h.fs2_files[("BOX2","INNER","KEEP.TXT")],b"sibling")
                self.assertNotIn(("BOX","INNER","KEEP.TXT"),self.h.fs2_files)
                self.restored()

    def install_directory_rename(self, uncertain):
        """Extend the flat peer rename to model moving a FatFs directory subtree."""
        h=self.h
        change=h._fs2_rename

        def rename_subtree(seq, data):
            old=h._fs2_lookup(h._fs2_unpack(bytes(data[:11])))
            new=h._fs2_lookup(h._fs2_unpack(bytes(data[11:22])))
            was_directory=old in h.fs2_dirs
            reply=change(seq,data)
            if not (was_directory and old not in h.fs2_dirs and new in h.fs2_dirs):
                return reply
            n=len(old)
            for path in list(h.fs2_dirs):
                if path[:n]==old:
                    h.fs2_dirs.remove(path)
                    h.fs2_dirs.add(new+path[n:])
            for path in list(h.fs2_files):
                if path[:n]==old:
                    h.fs2_files[new+path[n:]]=h.fs2_files.pop(path)
            if uncertain:
                return h._fs2_reply(h.CMD_FS2_RENAME,seq,h.ST_FS2_IO)
            return reply

        h._fs2_rename=rename_subtree

    def test_reopened_seek_error_survives_as_provider_status(self):
        self.start({"A.TXT": PAYLOAD})
        self.select(b"A.TXT")
        self.key(b"c")
        for char in b"\x08"*5+b"OUT.TXT":
            self.key(bytes([char]))
        self.h.hid_queue.extend(ENTER)
        for _ in range(3):
            self.d.reach("seek")
        # Run the actual SDK seek and inject one stale-status return before
        # its precise caller consumes the result, retaining the normal stack.
        z=self.d.z
        callsite=z.rd16(z.sp)
        code=self.d.data(callsite,8)
        mapped=z.mapper.entries[8]

        def returning(_):
            return (z.mapper.dat_bank==1 and z.mapper.entries[8]==mapped
                    and self.d.data(callsite,8)==code)

        self.assertIsNotNone(self.d.r.drive(z,50_000,{callsite},returning))
        z.hl,z.de=0xFFFF,0xFFEB  # SDCC long return of -KOS_ESTALE
        self.d.reach("desk_wait")
        self.d.check_text(112,88,"/fs/OUT.TXT")
        self.check_panel_text("No media",111)
        self.assertEqual(self.h.fs2_files[("OUT.TXT",)],PAYLOAD)
        self.assertEqual(self.h.fs2_files[("A.TXT",)],PAYLOAD)
        self.restored()

    def test_refresh_preserves_identity_in_provider_order(self):
        self.start({"A.TXT": b"one", "B.TXT": b"two", "C.TXT": b"three"})
        self.select(b"A.TXT")
        enumerate_rows = self.h._fs2_children
        self.h._fs2_children = lambda path: list(reversed(enumerate_rows(path)))
        self.key(b"r")
        self.assertEqual(self.listed(), [b"C.TXT", b"B.TXT", b"A.TXT"])
        self.assertEqual(self.selected(), b"A.TXT")
        self.restored()

    def test_copy_reopens_and_compares_independent_bytes(self):
        self.start({"A.TXT": PAYLOAD})
        self.key(desktop.DOWN)
        before = self.h.fs2_counts.copy()
        self.key(b"c")
        self.name(b"B.TXT")
        self.assertEqual(self.h.fs2_files[("A.TXT",)], PAYLOAD)
        self.assertIn(("B.TXT",), self.h.fs2_files)
        self.assertEqual(self.h.fs2_files[("B.TXT",)], PAYLOAD)
        self.assertEqual(self.h.fs2_counts[self.h.CMD_FS2_OPEN_RW] - before[self.h.CMD_FS2_OPEN_RW], 1)
        self.assertEqual(self.h.fs2_counts[self.h.CMD_FS2_OPEN_RO] - before[self.h.CMD_FS2_OPEN_RO], 2)
        self.assertGreaterEqual(self.h.fs2_counts[self.h.CMD_FS2_SYNC] - before[self.h.CMD_FS2_SYNC], 1)
        self.assertIn(b"B.TXT", self.listed())
        self.assertEqual(self.selected(), b"A.TXT")
        self.restored()

    def test_copy_targets_other_open_card_directory(self):
        self.start({"A.TXT": PAYLOAD, "BOX/KEEP.TXT": b"protected"})
        self.key(b"\t")
        self.key(b"w")
        self.select(b"BOX")
        self.key(b"n")
        self.assertTrue(self.d.slot(0)[7:].startswith(b"/fs/BOX\0"))
        self.key(b"\t")
        self.select(b"A.TXT")
        self.key(b"c")
        self.d.check_text(112,88,"/fs/BOX")
        self.key(ENTER)
        self.assertEqual(self.h.fs2_files[("BOX", "A.TXT")], PAYLOAD)
        self.assertEqual(self.h.fs2_files[("BOX", "KEEP.TXT")], b"protected")
        self.assertEqual(self.h.fs2_files[("A.TXT",)], PAYLOAD)
        self.assertIn(b"A.TXT", self.listed(0))
        self.assertEqual(self.selected(), b"A.TXT")
        self.restored()

    def test_applied_exclusive_create_with_no_handle_reports_destination(self):
        self.start({"A.TXT": PAYLOAD})
        self.select(b"A.TXT")
        open_file = self.h._fs2_open

        def lose_create_reply(seq, data, writable):
            reply = open_file(seq, data, writable)
            if writable:
                return self.h._fs2_reply(self.h.CMD_FS2_OPEN_RW, seq, self.h.ST_FS2_NO_HANDLE)
            return reply

        self.h._fs2_open = lose_create_reply
        self.key(b"c")
        self.name(b"OUT.TXT")
        self.assertEqual(self.h.fs2_files[("A.TXT",)], PAYLOAD)
        self.assertEqual(self.h.fs2_files[("OUT.TXT",)], b"")
        self.assertIn(b"OUT.TXT", self.listed())
        self.d.check_text(112,88,"/fs/OUT.TXT")
        # The exceptional peer retains its unknown token; the EXE has no
        # channel for it and has returned all acquired process resources.
        self.assertEqual(sum(slot is not None for slot in self.h.fs2_slots), 1)
        self.audit.assert_restored(self.memory, self.d.z, self.before)

    def test_faults_preserve_source_and_existing_file(self):
        for fault in ("full", "short", "sync", "cancel", "mismatch"):
            with self.subTest(fault=fault):
                self.start({"A.TXT": PAYLOAD, "KEEP.TXT": b"protected"})
                self.key(desktop.DOWN)
                self.install_fault(fault)
                self.key(b"c")
                self.name(b"OUT.TXT")
                files = self.h.fs2_files
                self.assertEqual(files[("A.TXT",)], PAYLOAD)
                self.assertEqual(files[("KEEP.TXT",)], b"protected")
                dest = files[("OUT.TXT",)]
                self.d.check_text(112,88,"/fs/OUT.TXT")
                if fault in ("full", "short", "cancel"):
                    self.assertLess(len(dest), len(PAYLOAD))
                    self.assertEqual(dest, PAYLOAD[:len(dest)])
                elif fault == "sync":
                    self.assertEqual(dest, PAYLOAD)
                else:
                    self.assertNotEqual(dest, PAYLOAD)
                    self.assertEqual(len(dest), len(PAYLOAD))
                self.restored()

    def install_fault(self, fault):
        h = self.h
        write, read, sync = h._fs2_write, h._fs2_read, h._fs2_sync
        writes = 0
        synced = False

        def on_write(seq, data):
            nonlocal writes
            writes += 1
            if writes == 2 and fault == "full":
                return h._fs2_reply(h.CMD_FS2_WRITE, seq, h.ST_FS2_NO_SPACE)
            if writes == 1 and fault == "cancel":
                h.hid_queue.extend(ESC)
            return write(seq, data)

        def on_read(seq, data):
            if fault != "short":
                return read(seq, data)
            source = ("A.TXT",)
            original = h.fs2_files[source]
            h.fs2_files[source] = original[:300]
            try:
                return read(seq, data)
            finally:
                h.fs2_files[source] = original

        def on_sync(seq, data):
            nonlocal synced
            if not synced:
                synced = True
                if fault == "sync":
                    return h._fs2_reply(h.CMD_FS2_SYNC, seq, h.ST_FS2_IO)
                if fault == "mismatch":
                    h.fs2_files[("OUT.TXT",)][123] ^= 1
            return sync(seq, data)

        h._fs2_write, h._fs2_read, h._fs2_sync = on_write, on_read, on_sync
