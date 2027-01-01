"""Run bounded native images and query their origin through real RST 30h gates."""

import json
import os
import shutil
import struct
import subprocess
import tarfile
import tempfile
import unittest
from pathlib import Path

from tests.required import require
from tests.test_programs import SDK_NAME, SDK_TARBALL, exepack
from tests.test_production_shell import (
    CARD_PROMPT, ProductionShellReplay, STEP_LIMIT, SYSTEM_DIR, SYSTEM_IMAGE, SYSTEM_MAP,
)
from tests.z80sim import StopSet

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "tests" / "target" / "process_extent"
BASE = 1017
BLOCK = 0x1D00
PATH = 0x1D80
TAIL = 0x1D70
CODE = 0x1C00
START, WAIT, EXEC_ORIGIN, CHDIR = 0x05, 0x16, 0x15, 0x0A
EINVAL, ENOENT, ENOSPC, EFAULT = 0x02, 0x05, 0x06, 0x0C
SENTINEL = b"\xA5\x5A"


def container(image):
    prefix = bytearray(b"x" * BASE)
    prefix[15:18] = b"ONE"
    return bytes(prefix) + image + b"packing and adjacent data" + b"TWO"


@require(Path(SDK_TARBALL).is_file(), "make sdk builds the independently installed fixture kit")
@require((ROOT / SYSTEM_DIR / SYSTEM_IMAGE).is_file(), "make image builds the production ROM")
class TestExecExtent(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        workspace = tempfile.TemporaryDirectory(prefix="kos-extent-")
        cls.addClassCleanup(workspace.cleanup)
        root = Path(workspace.name)
        with tarfile.open(SDK_TARBALL) as kit:
            kit.extractall(root, filter="data")
        app = shutil.copytree(SOURCE, root / "consumer")
        env = os.environ.copy()
        env["KOS_SDK_ROOT"] = str(root / SDK_NAME)
        subprocess.run(["make", "-s", "-j1"], cwd=app, env=env, check=True)
        cls.native = (app / "build/user/extent.exe").read_bytes()
        cls.header = exepack.parse_header(cls.native)
        cls.entry = exepack.LOAD_BASE + cls.header["entry_offset"]

    def boot(self, extra=None):
        files = {"BARE.EXE": self.native, "IMAGE.BIN": container(self.native)}
        if extra:
            files.update(extra)
        self.r = ProductionShellReplay.open(SYSTEM_DIR, SYSTEM_IMAGE, SYSTEM_MAP)
        self.z = self.r.make_cpu(True, files)
        self.r.run_to(self.z, CARD_PROMPT)
        self.r.idle(self.z)
        self.child_entries = []
        self.preflight = []
        self.launch_stack = []
        self.policy_room = []
        self.before = self.ledger()
        return self.z

    def ledger(self):
        z, r = self.z, self.r
        live = r.live_channels(z)
        active = tuple((i, r.process_bytes(z, i, 49, 5), r.process_bytes(z, i, 21, 8))
                       for i in range(32) if r.process_bytes(z, i, 49, 1)[0])
        owners = r.nucleus(r.syms["_kos_page_owner"])
        page_owners = bytes(z.phys[owners:owners + 128])
        filesystem = z.hid
        return (r.free_pages(z), page_owners, active, live, tuple(filesystem.fs2_slots),
                filesystem.fs2_counts[filesystem.CMD_FS2_WRITE],
                filesystem.fs2_counts[filesystem.CMD_FS2_OPEN_RW])

    def launch(self, path, tail=b"", extent=None, block=BLOCK, observe_stack=False,
               on_entry=None):
        z, r = self.z, self.r
        r.put(z, PATH, path)
        r.put(z, TAIL, tail)
        req = struct.pack("<4H", PATH, len(path), TAIL, len(tail))
        selector = START
        req += bytes([8 | (32 if extent is not None else 0), 0, 0])
        req += struct.pack("<H", 0x1d60)
        if extent is not None:
            r.put(z, 0x1d60, struct.pack("<2I", *extent))
        r.put(z, block, req)
        r.put(z, CODE, b"\xf7\x00")
        image = tuple(z.mapper.entries[8:])
        z.halted = False
        z.iff1 = z.iff2 = True
        z.pc, z.a, z.hl = CODE, selector, block
        watched = {self.entry, CODE + 1}
        if observe_stack:
            preflight = r.syms["_kernel_syscall_dispatch"]
            launch = r.syms["_kos_process_launch"]
            policy = r.syms["_kos_vfs_invoke"]
            stack = r.syms["kos_gate_stack"]
            top = r.syms["kos_gate_stack_top"]
            service = r.syms['_kos_service_invoke']
            watched.update((preflight, launch, policy, service))
        stops = StopSet(watched)
        interrupted = set()
        for _ in range(256):
            result, _ = z.run(STEP_LIMIT, stops=stops, check_first=False)
            self.assertEqual(result, "stop", bytes(z.sio_tx)[-120:])
            if observe_stack and z.mapper.dat_bank == 0 and stack <= z.sp <= top:
                if z.pc == preflight and z.mapper.physical(preflight) == r.nucleus(preflight):
                    self.preflight.append(top - z.sp - 2)
                if z.pc == launch:
                    self.launch_stack.append(top - z.sp)
                if z.pc == service and z.mapper.physical(service) == r.nucleus(service):
                    self.policy_room.append((z.a, z.sp - stack))
                if z.pc == policy and z.mapper.physical(policy) == r.nucleus(policy):
                    self.policy_room.append((z.a, z.sp - stack))
                    if z.a in (0xFA, 0xFC) and z.a not in interrupted:
                        interrupted.add(z.a)
                        z.nmi_pending = True
            if z.mapper.dat_bank == 1:
                if z.pc == CODE + 1 and tuple(z.mapper.entries[8:]) == image:
                    if selector == START and not z.f & 1:
                        selector = WAIT
                        z.pc, z.a, z.hl = CODE, selector, block
                        continue
                    self.assertEqual(self.ledger(), self.before)
                    return bool(z.f & 1), z.a if z.f & 1 else z.hl
                if z.pc == self.entry and z.mapper.entries[8] != image[0]:
                    self.child_entries.append(z.mapper.entries[8])
                    if on_entry:
                        on_entry(z)
        self.fail("launch did not return in the original mapping")

    def test_bare_and_bounded_bank_segments_with_full_status(self):
        self.boot()
        self.assertEqual(self.header["segment_count"], 2)
        self.assertNotEqual((BASE + len(self.native)) % 512, 0)
        for index in range(4):
            with self.subTest(repeat=index):
                self.assertEqual(self.launch(b"/fs/BARE.EXE", b"B", block=0x1FF3),
                                 (False, 0xFFFF))
                filesystem = self.z.hid
                opens = filesystem.fs2_counts[filesystem.CMD_FS2_OPEN_RO]

                def check_loader_open(z):
                    self.assertEqual(z.hid.fs2_counts[z.hid.CMD_FS2_OPEN_RO] - opens, 1)
                    self.assertFalse(any(z.hid.fs2_slots))

                self.assertEqual(self.launch(b"/fs/IMAGE.BIN", b"I", (BASE, len(self.native)),
                                             on_entry=check_loader_open), (False, 0xFFFF))
        self.assertEqual(self.launch(b"/fs/BARE.EXE", b"Z"), (False, 0))
        self.assertEqual(len(self.child_entries), 9)

    def test_nested_origin_beyond_the_old_depth_limit(self):
        self.boot()
        self.assertEqual(self.launch(b"/fs/BARE.EXE", b"1"), (False, 0xFFFB))
        self.assertEqual(len(self.child_entries), 4)
        self.assertEqual(len(set(self.child_entries)), 4)

    def test_stack_boundaries_and_primary_and_segment_rollback(self):
        z = self.boot()
        r = self.r
        gate = (r.syms["kos_gate_stack"], r.syms["kos_gate_stack_top"])
        spans = {"gate": gate}
        for name, symbol in (("driver", "kos_driver_stack"),
                             ("irq", "irq_isr_stack"),
                             ("copy", "kos_driver_copy_stack")):
            spans[name] = (r.syms[symbol], r.syms[symbol + "_top"])
        canaries = {}
        for name, (start, end) in spans.items():
            physical = z.mapper.physical(start) if name == "gate" else r.nucleus(start)
            pattern = (SENTINEL * (end - start))[:end - start]
            z.phys[physical:physical + len(pattern)] = pattern
            canaries[name] = (physical, pattern)

        self.assertEqual(self.launch(b"/fs/BARE.EXE", b"B", observe_stack=True), (False, 0xFFFF))
        self.assertEqual(self.launch(b"/fs/IMAGE.BIN", b"I", (BASE, len(self.native)),
                                     observe_stack=True), (False, 0xFFFF))
        owners = r.nucleus(r.syms["_kos_page_owner"])
        free = r.nucleus(r.syms["_kos_page_free"])
        prior = bytes(z.phys[owners:owners + 128])
        available = [i for i, owner in enumerate(prior) if owner == 0]
        self.assertGreater(len(available), 9)
        # The zone's pages take no memory, so the primary needs fewer than
        # seven: one page short of it, then enough for it but no segment.
        zoned = sum(byte >> 3 & 7 for byte in self.native[0x20:0x24])
        self.assertGreater(zoned, 0)
        for remaining in (6 - zoned, 7 - zoned):
            for index in available[remaining:]:
                z.phys[owners + index] = 0x80
            z.phys[free] = remaining
            self.before = self.ledger()
            self.assertEqual(self.launch(b"/fs/IMAGE.BIN", b"I", (BASE, len(self.native)),
                                         observe_stack=True), (True, ENOSPC))
            z.phys[owners:owners + 128] = prior
            z.phys[free] = len(available)
        self.before = self.ledger()
        self.assertEqual(self.launch(b"/fs/IMAGE.BIN", b"I", (BASE, len(self.native)),
                                     observe_stack=True), (False, 0xFFFF))
        self.assertEqual(len(self.child_entries), 3)
        self.assertTrue(self.preflight and self.launch_stack and self.policy_room)
        self.assertLessEqual(max(self.preflight), 32)
        self.assertEqual(set(self.launch_stack), {0})
        self.assertGreaterEqual(min(room for _, room in self.policy_room), 128)
        used = {}
        for name, (start, pattern) in canaries.items():
            changed = [i for i, byte in enumerate(pattern) if z.phys[start + i] != byte]
            used[name] = len(pattern) - min(changed) if changed else 0
            self.assertLess(used[name], len(pattern), name)
        print("EXEC stack preflight", self.preflight, "launch_stack", self.launch_stack,
              "policy entrance and room", self.policy_room, "written stack bytes", used)

    def test_bounded_invitation_and_pause_are_independent(self):
        self.boot()
        for mode, want in ((b"P", b"\x00KP" + bytes(9)),
                           (b"V", b"\x01\x00\x00\x00\x34\x12" + bytes(6))):
            incoming = []

            def read_carrier(z):
                incoming.append(bytes(z.rd(0x40 + i) for i in range(12)))

            self.assertEqual(self.launch(b"/fs/BARE.EXE", mode, on_entry=read_carrier),
                             (False, 0xFFFF))
            self.assertEqual(incoming, [bytes(12), want])
        self.assertEqual(len(self.child_entries), 4)

    def test_origin_remains_queryable_after_media_removal(self):
        self.boot()

        def remove_card(z):
            z.hid.fs2_media = False
            z.hid.fs2_bump_generation()

        self.assertEqual(self.launch(b"/fs/IMAGE.BIN", b"I", (BASE, len(self.native)),
                                     on_entry=remove_card), (False, 0x5321))
        self.assertEqual(len(self.child_entries), 1)

    def test_bad_extents_and_validation_do_not_execute(self):
        malformed_header = bytearray(self.native)
        struct.pack_into("<I", malformed_header, 20, 0xFFFFFFF8)
        malformed_segment = bytearray(self.native)
        struct.pack_into("<I", malformed_segment,
                         self.header["segment_table_offset"] + 8, len(self.native))
        self.boot({"HEADER.BIN": container(malformed_header),
                   "SEGMENT.BIN": container(malformed_segment)})
        limits = [(0, 0), (BASE, 0), (0xFFFFFFFF, 8), (BASE, 0xFFFFFFFF),
                  (BASE, len(self.native) - 1), (BASE, 39),
                  (BASE, len(self.native) + 1024)]
        for extent in limits:
            with self.subTest(extent=extent):
                self.assertEqual(self.launch(b"/fs/IMAGE.BIN", b"I", extent), (True, EINVAL))
        for path in (b"/fs/HEADER.BIN", b"/fs/SEGMENT.BIN"):
            self.assertEqual(self.launch(path, b"I", (BASE, len(self.native))), (True, EINVAL))
        self.assertEqual(self.launch(b"/fs/IMAGE.BIN", b"I", (BASE, len(self.native)),
                                     block=0x1FF8), (True, EINVAL))
        self.assertEqual(self.child_entries, [])

    def test_relative_canonical_bounds(self):
        parents = "/".join(["AAAAAAAA"] * 12)
        ok = f"{parents}/BB/TARGETXX.EXE"
        overflow = f"{parents}/CCC/TARGETXX.EXE"
        self.assertEqual(len("/fs/" + ok), 127)
        self.assertEqual(len("/fs/" + overflow), 128)
        z = self.boot({ok: self.native, overflow: self.native})
        for directory, expected in (("BB", (False, 0xFFFF)), ("CCC", (True, EINVAL))):
            chdir = f"/fs/{parents}/{directory}".encode("ascii")
            self.r.put(z, PATH, chdir)
            self.r.put(z, BLOCK, struct.pack("<2H", PATH, len(chdir)))
            self.assertEqual(self.r.syscall(z, CHDIR, BLOCK)[:2], (0, 0))
            opened = z.hid.fs2_counts[z.hid.CMD_FS2_OPEN_RO]
            self.assertEqual(self.launch(b"TARGETXX.EXE", b"L"), expected)
            self.assertEqual(z.hid.fs2_counts[z.hid.CMD_FS2_OPEN_RO] - opened,
                             1 if directory == "BB" else 0)
        self.assertEqual(len(self.child_entries), 1)

    def test_query_rejects_unmapped_second_page_before_any_write(self):
        z = self.boot()
        r = self.r
        out, capacity = 0x1FFC, 32
        pattern = SENTINEL * (capacity // 2)
        r.put(z, out, pattern)
        r.put(z, BLOCK, struct.pack("<2H", out, capacity))
        expected = b"/system/shell.exe\0"
        self.assertEqual(r.syscall(z, EXEC_ORIGIN, BLOCK)[:2], (len(expected) - 1, 0))
        self.assertEqual(bytes(z.rd(out + i) for i in range(capacity)),
                         expected + pattern[len(expected):])
        r.put(z, out, pattern)
        prior = z.mapper.entries[9]
        cached = bytes(z.rd(0xEF21 + i) for i in range(2))
        z.wr(0xEF22, 0)  # Invalidate the cached-image identity before changing DAT.
        z.mapper.entries[9] = 0x40  # No PMA memory on Mk2.
        z.wr(0xEF19, 0x40)  # Working DAT mirror.
        try:
            self.assertEqual(r.syscall(z, EXEC_ORIGIN, BLOCK)[1], 1)
            self.assertEqual(z.a, EFAULT)
        finally:
            z.mapper.entries[9] = prior
            z.wr(0xEF19, prior)
            r.put(z, 0xEF21, cached)
        self.assertEqual(bytes(z.rd(out + i) for i in range(capacity)), pattern)

    def test_all_seven_namespace_rows_through_the_mapped_gates(self):
        """One booted application drives seven independent namespace identities."""
        z = self.boot({"ROW%d/F" % i: b"row" for i in range(7)})
        r, out = self.r, 0x1100
        current = r.nucleus(r.syms["_process_running_pid"])
        self.assertEqual(z.phys[current], 0)
        origins = [b"/system/shell.exe"] + [b"/fs/ROW%d/F" % i for i in range(1, 7)]
        directories = [b"/fs/ROW%d" % i for i in range(7)]

        def pause(name):
            r.put(z, BLOCK, struct.pack("<HH", out, 128))
            r.put(z, CODE, b"\xF7\0")
            z.halted = z.iff1 = z.iff2 = False
            z.pc, z.a, z.hl = CODE, 0x0B, BLOCK
            stop = r.syms[name] & 0xFFFF
            self.assertEqual(z.run(STEP_LIMIT, stops=StopSet([stop]))[0], "stop")
            self.assertEqual(z.mapper.dat_bank, 0)
            return {n: getattr(z, n) for n in ("pc", "sp", "a", "f", "hl", "de",
                                              "b", "c", "ix", "iy", "iff1", "iff2")}

        def invoke(name, state, a=0, hl=0, extra=b""):
            z.sp = state["sp"] - 8 - len(extra)
            r.put(z, z.sp, extra)
            z.push16(CODE + 4)
            z.pc, z.a, z.hl = r.syms[name] & 0xFFFF, a, hl
            self.assertEqual(z.run(STEP_LIMIT, stops=StopSet([CODE + 4]))[0], "stop")
            return z.de

        def finish(state):
            for name, value in state.items():
                setattr(z, name, value)
            self.assertEqual(z.run(STEP_LIMIT, stops=StopSet([CODE + 1]))[0], "stop")
            self.assertEqual(z.f & 1, 0)

        def check(selector, expected):
            r.put(z, BLOCK, struct.pack("<HH", out, 128))
            self.assertEqual(r.syscall(z, selector, BLOCK)[:2], (len(expected), 0))
            self.assertEqual(bytes(z.rd(out + i) for i in range(len(expected) + 1)),
                             expected + b"\0")

        state = pause("_kos_vfs_dispatch")
        pair = tuple(r.prepared_pages("vfs")[3:5])
        self.assertEqual(tuple(z.mapper.entries[3:5]), pair)
        # Synthetic simultaneous identities have independent namespaces
        # and no terminal custody. The foreground loan has one borrower.
        z.wr(r.syms["_process_start_flags"], 0)
        for pid in range(1, 7):
            self.assertEqual(invoke("_process_slot_alloc", state), pid)
            r.put(z, PATH, origins[pid] + b"\0")
            args = struct.pack("<HH", out, PATH)
            self.assertEqual(invoke("_vfs_process_start", state, pid, 0, args), 0)
            self.assertEqual(tuple(z.mapper.entries[3:5]), pair)
        finish(state)
        for pid, path in enumerate(directories):
            z.phys[current] = pid
            check(0x0B, b"/fs")
            r.put(z, PATH, path + b"\0")
            r.put(z, BLOCK, struct.pack("<HH", PATH, len(path)))
            self.assertEqual(r.syscall(z, CHDIR, BLOCK)[:2], (0, 0))
        for pid in reversed(range(7)):
            z.phys[current] = pid
            check(0x0B, directories[pid])
            check(EXEC_ORIGIN, origins[pid])
        state = pause("_kernel_syscall_dispatch")
        for pid in range(1, 7):
            invoke("_process_slot_release", state, pid)
        finish(state)
        self.assertEqual(self.ledger(), self.before)
        check(0x0B, directories[0])
        check(EXEC_ORIGIN, origins[0])

    def test_zero_capacity_precedes_missing_origin(self):
        z = self.boot()
        r = self.r
        out = 0x1050
        origin = b"/system/shell.exe\0"
        physical = (r.read(z, "_process_namespace_page") << 13) + 128
        size = 128
        # Simulate the existing no-file process state with the owner still live.
        origin_at = z.phys.find(origin, physical, physical + size)
        self.assertGreaterEqual(origin_at, physical)
        self.assertEqual(z.phys.find(origin, origin_at + 1, physical + size), -1)
        r.put(z, out, SENTINEL * 16)
        z.phys[origin_at] = 0
        try:
            for capacity, errno in ((0, EINVAL), (32, ENOENT)):
                r.put(z, BLOCK, struct.pack("<2H", out, capacity))
                self.assertEqual(r.syscall(z, EXEC_ORIGIN, BLOCK)[1], 1)
                self.assertEqual(z.a, errno)
        finally:
            z.phys[origin_at] = origin[0]
        self.assertEqual(bytes(z.rd(out + i) for i in range(32)), SENTINEL * 16)
