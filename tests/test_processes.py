#!/usr/bin/env python3
"""Processes and extended-memory objects on Zephyr-80 pages.

The image (tests/target/process_fixture/, `make process_test`) is the nucleus's page
allocator, page copy, view and activation operations, launch gate,
process lifecycle, page loader, extended-memory family and event syscalls
built for (architecture 2.7.6), with the syscall gate, the IRQ
executive and the event core, around a bootstrap, a C syscall dispatcher
(EXIT, EXEC, EVENT_RETURN, XMEM_*) and one program.  The kernel launcher
runs the program at depth 1; the tests drive every process through the
program's fragments - a syscall, the view vector, a copy through plain
pointers - and read the machine back: registers, SP,
both DAT banks, the mirrors, the cached-image identity, the page owners.

The named build artifacts are required prerequisites.
"""

import os
import sys
import unittest
from tests.required import require

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)

sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, os.path.join(ROOT, "tests", "subsys"))

import exepack  # noqa: E402
import gen_exe_fixtures as fixtures  # noqa: E402
import z80sim  # noqa: E402
from z80sim import StopSet, Z80  # noqa: E402

BUILD = os.path.join(ROOT, "build-process-test")
IMAGE = os.path.join(BUILD, "process_test.bin")
MAP = os.path.join(BUILD, "process_test.map")
LIMIT = 6000000

PAGE = 0x2000
KERNEL_PAGES = {1: 0x81, 2: 0x82, 3: 0x83, 4: 0x84, 6: 0x86, 7: 0xFF, 11: 0x8B, 12: 0x8C}
NUCLEUS = (0x80, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8B, 0x8C, 0xFF)
SYSTEM_PAGE0 = 0x80
COMMON_PAGE = 0xFF
OWNER_FREE, OWNER_NUCLEUS = 0x00, 0x80
DAT_STATE = 0xEF10                    # memory.inc KOS_DAT_STATE_BASE
DAT_CACHED = 0xEF21
CTL_SYSTEM, CTL_WORKING = 0x02, 0x03
ARGS = 0x0400                         # argument blocks, process page 0
NMI_STUB = bytes([0xC3, 0x08, 0xEF])  # JP KOS_RT_VECTOR
PROGRAM_BSS = 0x100

EXIT, EXEC = 0x00, 0x7D  # Fixture-only START + WAIT for nested return exercises
START, WAIT = 0x05, 0x16
KILL, KILLED, ESTALE = b"\x0c", 137, 0x15  # WAIT operation, exit status
ALLOC, FREE, READ, WRITE, INFO = 0x20, 0x21, 0x22, 0x23, 0x24
SEG_INFO = 0x26
UNASSIGNED_CALLS = (0x27, 0x2C)  # return KOS_ENOSYS
INVALID_ALLOC_FLAG = 0x0001
EINVAL, EBUSY, ENOSPC, ENOSYS, EFAULT = 0x02, 0x04, 0x06, 0x01, 0x0C
PREPARE, RELEASE = 0x2E, 0x2F
EVENT_RETURN = 0x0E
CTC3_VECTOR = 0x06                    # IM 2 vector byte of CTC channel 3
OPEN, CLOSE, REPLACE = 0x01, 0x02, 0x05  # RST 28h: H = the view operation
ENOTSUP, EIO = 0x07, 0x0A
UNITS = 0x0002
# The program's zones (formats/include/exe.h): zone 1 pages 1-2 (working
# entries 9-10), zone 2 page 3 (entry 11); clear of page 0 (the program
# and its blocks) and the stack (page 6).
ZONE1 = 0x40 | (2 << 3) | 1
ZONE2 = 0x40 | (1 << 3) | 3
VIEW_SIZE, VIEW_MAX = 12, 16
UNKNOWN_FLAG = 0x0004
HIGH = bytes(2)                       # offset_high, reserved: the 10-byte block

REGS = ("b", "c", "d", "e", "ix", "iy", "alt_a", "alt_f", "alt_b",
        "alt_c", "alt_d", "alt_e", "alt_h", "alt_l")
ABI_REGS = ("b", "c", "d", "e", "ix", "iy", "sp")   # docs/abi.md 1
COPY_WINDOWS = (5, 6)                 # memory.inc KOS_DAT_COPY_*_ENTRY


def kphys(addr):
    """A nucleus address (kernel data, common) as a physical address."""
    return KERNEL_PAGES[addr >> 13] * PAGE | (addr & 0x1FFF)


def hardware(z):
    m = z.mapper
    return tuple(m.entries) + ((m.map_enable << 1) | m.dat_bank,)


def mirror(z):
    base = kphys(DAT_STATE)
    return tuple(z.phys[base:base + 17])


def cached(z):
    base = kphys(DAT_CACHED)
    return z.phys[base] | (z.phys[base + 1] << 8)


def le16(value):
    return bytes([value & 0xFF, value >> 8])


def pattern(seed, length):
    return bytes((seed + i * 7 + (i >> 8)) & 0xFF for i in range(length))


@require(os.path.isfile(IMAGE), "make process_test builds the image")
class ProcessFixtureCase(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(IMAGE, "rb") as handle:
            cls.rom = handle.read()
        cls.syms = z80sim.read_symbols(MAP)

    def sym(self, name):
        return self.syms[name] & 0xFFFF

    # ---- the machine ---------------------------------------------------
    def boot(self):
        z = Z80(self.rom, b"")
        self.run_to(z, ("p_idle",))
        self.assertEqual(self.running(z), 0)
        return z

    def run_to(self, z, names, limit=LIMIT):
        stops = [self.sym(name) for name in names]
        reason, _ = z.run(limit, stops=StopSet(stops), check_first=False)
        self.assertEqual(reason, "stop", "none of %s reached" % (names,))
        return z.pc

    def kbytes(self, z, name, length, offset=0):
        base = kphys(self.sym(name) + offset)
        return bytes(z.phys[base:base + length])

    def kword(self, z, name, offset=0):
        data = self.kbytes(z, name, 2, offset)
        return data[0] | (data[1] << 8)

    def running(self, z):
        return self.kbytes(z, "_process_running_pid", 1)[0]

    def slot(self, z, pid):
        return hardware(z)[5] * PAGE + pid * 256

    def view_base(self, z, pid=None):
        if pid is None:
            pid = self.running(z)
        return self.kbytes(z, "_kos_view_page", 1)[0] * PAGE + pid * 256

    def object_base(self, z, pid):
        page, slot = self.field(z, pid, 253, 2)
        self.assertTrue(page >= 128 and slot < 9)
        return page * PAGE + slot * 832

    def object_snapshot(self, z):
        pages = self.kbytes(z, "_private_objects", 40)[::10]
        return (self.kbytes(z, "_private_objects", 1064), self.kbytes(z, "_shm_links", 512),
                self.kbytes(z, "_xmem_table", 15 * 26),
                tuple(bytes(z.phys[p * PAGE:(p+1) * PAGE]) for p in pages if p))

    def channel(self, z, pid, slot, tag, endpoint, obj):
        """Inject one ordinary test binding together with its counted reference."""
        row = self.slot(z, pid) + 156 + 4 * slot
        if z.phys[row+1] == 255:
            at = self.kbytes(z, "_ipc_refs_page", 1)[0] * PAGE + 512 * endpoint + 2 * obj
            z.phys[at] += 1
        z.phys[row:row+4] = bytes([tag, pid, endpoint, obj])
        return row

    def field(self, z, pid, offset, length):
        at = self.slot(z, pid) + offset
        return bytes(z.phys[at:at+length])

    def image(self, z, pid):
        return self.field(z, pid, 21, 8)

    def states(self, z):
        return bytes(self.field(z, pid, 49, 1)[0] for pid in range(32))

    def image_addr(self, pid):
        # Only the installed running-home copy has a resident identity.
        return self.sym("_process_home")

    def owners(self, z):
        return self.kbytes(z, "_kos_page_owner", 128)

    def free_pages(self, z):
        return self.owners(z).count(OWNER_FREE)

    def owned(self, z, pid):
        return [0x80 + i for i, o in enumerate(self.owners(z))
                if o == pid + 1]

    # ---- the running program's view (its working bank) ----------------
    def view(self, z, addr):
        return z.mapper.entries[8 + (addr >> 13)] * PAGE | (addr & 0x1FFF)

    def put(self, z, addr, data):
        for i, byte in enumerate(data):
            z.phys[self.view(z, addr + i)] = byte

    def get(self, z, addr, length):
        return bytes(z.phys[self.view(z, addr + i)] for i in range(length))

    def set_regs(self, z, seed):
        for i, name in enumerate(REGS):
            width = 0xFFFF if name in ("ix", "iy") else 0xFF
            setattr(z, name, (seed * 37 + i * 91 + 0x5A) & width)

    def call(self, z, number, block=b"", seed=1, stops=("p_return",)):
        """One syscall from p_call with `block` at ARGS.  Returns the
        registers the gate preserves, as they were before the call."""
        self.put(z, ARGS, block)
        self.set_regs(z, seed)
        z.a = number
        z.h, z.l = ARGS >> 8, ARGS & 0xFF
        z.pc = self.sym("p_call")
        z.iff1 = z.iff2 = True
        before = {name: getattr(z, name) for name in REGS + ("sp",)}
        self.run_to(z, stops)
        return before

    def ok(self, z, number, block=b"", seed=1):
        self.call(z, number, block, seed)
        self.assertEqual(z.f & 1, 0, "syscall %02Xh failed: %02Xh"
                         % (number, z.a))
        return z.h << 8 | z.l

    def fails(self, z, number, block, error):
        state = (hardware(z), self.owners(z))
        self.call(z, number, block)
        self.assertEqual((z.f & 1, z.a, z.h << 8 | z.l), (1, error, 0))
        self.assertEqual((hardware(z), self.owners(z)), state)

    def exec_child(self, z, tail=b"", seed=2):
        """EXEC from the running program; returns at the child's idle."""
        parent = self.running(z)
        tail_at = 0x0500
        self.put(z, tail_at, tail)
        block = le16(0x0600) + le16(1) + le16(tail_at) + le16(len(tail))
        before = self.call(z, EXEC, block, seed, stops=("p_idle",))
        self.assertNotEqual(self.running(z), parent)
        # The child's run leaves the parent what the ABI preserves.
        return {name: before[name] for name in ABI_REGS}

    def exit(self, z, status):
        self.put(z, ARGS, le16(status))
        z.a = EXIT
        z.h, z.l = ARGS >> 8, ARGS & 0xFF
        z.pc = self.sym("p_call")
        self.run_to(z, ("p_return",))

    def alloc(self, z, size, flags=0):
        return self.ok(z, ALLOC, le16(size) + le16(flags))

    def write(self, z, handle, offset, buffer, data):
        self.put(z, buffer, data)
        moved = self.ok(z, WRITE, le16(handle) + le16(offset) +
                        le16(buffer) + le16(len(data)) + HIGH)
        self.assertEqual(moved, len(data))

    def read(self, z, handle, offset, buffer, length):
        moved = self.ok(z, READ, le16(handle) + le16(offset) +
                        le16(buffer) + le16(length) + HIGH)
        self.assertEqual(moved, length)
        return self.get(z, buffer, length)

    def copy(self, z, src, dst, length):
        """LDIR in the program's own mapping (plain pointers)."""
        z.h, z.l = src >> 8, src & 0xFF
        z.d, z.e = dst >> 8, dst & 0xFF
        z.b, z.c = length >> 8, length & 0xFF
        z.pc = self.sym("p_copy")
        self.run_to(z, ("p_copy_done",))

    def assert_preserved(self, z, before):
        for name, value in before.items():
            self.assertEqual(getattr(z, name), value, name)

    def assert_program_context(self, z, pid):
        image = self.image(z, pid)
        self.assertEqual(self.running(z), pid)
        self.assertEqual(hardware(z)[8:16], tuple(image))
        self.assertEqual(hardware(z)[16], CTL_WORKING)
        self.assertEqual(hardware(z)[0], SYSTEM_PAGE0)
        self.assertEqual(mirror(z), hardware(z))
        self.assertEqual(self.kbytes(z, "kos_gate_open", 1)[0], 0)

    def state(self, z):
        """The mapping a program sees and the nucleus restores: both
        banks but the copy windows (the nucleus's own, undefined between
        calls), the control register, the mirrors and the cached image."""
        def program(regs):
            return tuple(v for r, v in enumerate(regs)
                         if r not in COPY_WINDOWS)
        return (program(hardware(z)), program(mirror(z)), cached(z))


class TestPages(ProcessFixtureCase):
    def test_view_and_reference_pages_clear_before_first_bind(self):
        z = Z80(self.rom, b"")
        self.run_to(z, ("_process_init",))
        back = z.rd16(z.sp)
        owners = self.owners(z)
        self.run_to(z, ("_process_namespace_open",))
        # All four pages belong to the nucleus now. Only the two new,
        # uninitialized pages are poisoned, before the first clear.
        pages = [self.kbytes(z, name, 1)[0] for name in
                 ("_kos_view_page", "_ipc_refs_page")]
        startup = [hardware(z)[5], self.kbytes(z, "_process_namespace_page", 1)[0], *pages]
        self.assertEqual(len(set(startup)), 4)
        for page in startup:
            self.assertGreaterEqual(page, 0x80)
            self.assertEqual(owners[page - 0x80], OWNER_FREE)
        for page in pages:
            self.assertEqual(self.owners(z)[page - 0x80], OWNER_NUCLEUS)
            z.phys[page*PAGE:(page+1)*PAGE] = b"\xa5" * PAGE
        reason, _ = z.run(LIMIT, stops=StopSet([back]), check_first=False)
        self.assertEqual(reason, "stop")
        for page in pages:
            self.assertEqual(bytes(z.phys[page*PAGE:(page+1)*PAGE]), bytes(PAGE))
        self.run_to(z, ("p_idle",))
        self.assertEqual(self.running(z), 0)

    def test_the_program_runs_on_its_own_pages(self):
        z = self.boot()
        owners = self.owners(z)
        for page in NUCLEUS:
            self.assertEqual(owners[page - 0x80], OWNER_NUCLEUS)
        image = self.image(z, 0)
        self.assertEqual(sorted(image[:7]), self.owned(z, 0))
        self.assertEqual(image[7], COMMON_PAGE)
        self.assertEqual(self.free_pages(z), 128 - len(NUCLEUS) - 7)
        self.assert_program_context(z, 0)
        self.assertEqual(cached(z), self.image_addr(0))
        self.assertEqual(self.kword(z, "_kos_dat_running"),
                         self.image_addr(0))
        # Page zero: the five entry stubs, the startup block, zeroes.
        entry = self.sym("kos_syscall_entry")
        views = self.sym("kos_view_entry")
        calls = self.sym("kos_call_entry")
        page0 = bytes(z.phys[image[0] * PAGE:image[0] * PAGE + 0x100])
        self.assertEqual(page0[0x20:0x23],
                         bytes([0xC3, calls & 0xFF, calls >> 8]))
        self.assertEqual(page0[0x28:0x2B],
                         bytes([0xC3, views & 0xFF, views >> 8]))
        self.assertEqual(page0[0x30:0x33],
                         bytes([0xC3, entry & 0xFF, entry >> 8]))
        self.assertEqual(page0[0x66:0x69], NMI_STUB)
        self.assertEqual(page0[0x80:0x83], bytes([1, 0, 0]))
        # RST 38h, which a closed zone runs into: LD SP,2000h, then EXIT
        # with a block that is refused.
        self.assertEqual(page0[0x38:0x3F], bytes.fromhex("310020AF676FF7"))
        rest = (page0[:0x20] + page0[0x23:0x28] + page0[0x2B:0x30] +
                page0[0x33:0x38] + page0[0x3F:0x66] +
                page0[0x69:0x80])
        self.assertEqual(rest, bytes(len(rest)))
        # The image from ROM, then its BSS.
        size = self.sym("p_end") - self.sym("p_entry")
        self.assertEqual(self.get(z, 0x0100, size),
                         self.rom[0x0100:0x0100 + size])
        self.assertEqual(self.get(z, 0x0100 + size, PROGRAM_BSS),
                         bytes(PROGRAM_BSS))


class TestExec(ProcessFixtureCase):
    def test_exec_and_exit_return_the_parents_exact_state(self):
        z = self.boot()
        owners = self.owners(z)
        state = self.state(z)
        before = self.exec_child(z, b"hello, child")
        child = self.running(z)
        self.assertEqual(child, 1)
        self.assert_program_context(z, child)
        self.assertEqual(self.kword(z, "_kos_dat_running"),
                         self.image_addr(child))
        self.assertEqual(self.get(z, 0x80, 15),
                         bytes([1, 12]) + b"hello, child\x00")
        self.assertTrue(set(self.image(z, child)[:7]).isdisjoint(
            self.image(z, 0)))
        self.assertEqual(self.free_pages(z), owners.count(OWNER_FREE) - 7)
        self.exit(z, 0x1234)
        self.assert_preserved(z, before)
        self.assertEqual((z.h << 8 | z.l, z.f & 1), (0x1234, 0))
        self.assertTrue(z.iff1)
        self.assertEqual(self.state(z), state)
        self.assertEqual(self.owners(z), owners)
        self.assert_program_context(z, 0)

    def test_a_child_without_zones_gets_an_empty_zone_row(self):
        """Every exec writes the child's zone row (the program loader's
        EXE zone bytes, none here), whatever the slot held before."""
        z = self.boot()
        for pid in range(32):
            row = self.slot(z, pid) + 37
            z.phys[row:row+8] = bytes([0xff]) * 8
        # A raw-ROM program has no header. Never take its plan from the
        # first four bytes of the borrowed caller page.
        self.put(z, 0, bytes([ZONE1, ZONE2, 0, 0]))
        self.exec_child(z)
        child = self.running(z)
        self.assertEqual(self.field(z, child, 37, 8),
                         bytes(8))
        # The parent's row is not the child's to touch.
        self.assertEqual(self.field(z, 0, 37, 8), bytes([0xFF]) * 8)

    def test_a_child_that_returns_from_its_entry_exits_with_efault(self):
        z = self.boot()
        owners = self.owners(z)
        state = self.state(z)
        before = self.exec_child(z)
        self.assertEqual(z.sp, 0xDFFE)                 # the trap on top
        z.pc = self.sym("p_ret")
        self.run_to(z, ("p_return",))
        self.assert_preserved(z, before)
        self.assertEqual((z.h << 8 | z.l, z.f & 1), (EFAULT, 0))
        self.assertEqual(self.state(z), state)
        self.assertEqual(self.owners(z), owners)
        self.assert_program_context(z, 0)

    def test_page_counts_return_after_100_cycles(self):
        z = self.boot()
        owners = self.owners(z)
        handles = set()
        for i in range(100):
            self.exec_child(z, seed=i)
            a = self.alloc(z, 0x4800)                  # three pages
            b = self.alloc(z, 0x2000)
            self.write(z, b, 0x10, 0x1000, pattern(i, 64))
            self.ok(z, FREE, le16(a))
            self.exit(z, i)                            # b left to exit
            self.assertEqual(z.h << 8 | z.l, i)
            self.assertEqual(self.owners(z), owners)
            h = self.alloc(z, 0x2001)                  # two pages
            handles.add(h)
            self.ok(z, FREE, le16(h))
            self.assertEqual(self.owners(z), owners)
        self.assertGreater(len(handles), 1)            # generations move
        self.assert_program_context(z, 0)

    def test_nested_children_keep_every_open_crossing(self):
        """Three levels of EXEC: each completed parent return
        restores its exact bank,
        its objects and its registers; a fifth level is also admitted.  The
        zones' part is TestViewBoundaries'."""
        z = self.boot()
        b = self.alloc(z, 0x4000)
        self.write(z, b, 0, 0x2000, pattern(1, 0x400))
        parent_bank = hardware(z)[8:16]
        before = self.exec_child(z, b"child", seed=3)
        child = self.running(z)
        c = self.alloc(z, 0x2000)
        self.write(z, c, 0x100, 0x3000, pattern(2, 0x80))
        child_bank = hardware(z)[8:16]
        child_before = self.exec_child(z, b"grandchild", seed=4)
        grandchild = self.running(z)
        d = self.alloc(z, 0x6000)
        self.write(z, d, 0x1FF0, 0x1F00, pattern(3, 0x40))
        self.assertEqual(self.read(z, d, 0x1FF0, 0x4000, 0x40),
                         pattern(3, 0x40))
        # Enter a fifth application, past the retired depth-four limit.
        self.exec_child(z, seed=5)
        self.assertEqual(self.running(z), 3)
        owners = self.owners(z)
        self.exec_child(z, seed=6)
        self.assertEqual(self.running(z), 4)
        self.exit(z, 0x5555)
        self.assertEqual(self.running(z), 3)
        self.assertEqual(z.hl, 0x5555)
        self.assertEqual(self.owners(z), owners)
        self.exit(z, 0x4444)
        self.assertEqual(self.running(z), grandchild)
        self.exit(z, 0x3333)
        self.assertEqual(self.running(z), child)
        self.assert_preserved(z, child_before)
        self.assertEqual(z.h << 8 | z.l, 0x3333)
        self.assertEqual(hardware(z)[8:16], child_bank)
        self.assertEqual(mirror(z), hardware(z))
        self.assertEqual(self.read(z, c, 0x100, 0x3000, 0x80),
                         pattern(2, 0x80))
        self.exit(z, 0x2222)
        self.assertEqual(self.running(z), 0)
        self.assert_preserved(z, before)
        self.assertEqual(z.h << 8 | z.l, 0x2222)
        self.assertEqual(hardware(z)[8:16], parent_bank)
        self.assertEqual(hardware(z)[16], CTL_WORKING)
        self.assertEqual(hardware(z)[0], SYSTEM_PAGE0)
        self.assertEqual(mirror(z), hardware(z))
        self.assertEqual(self.read(z, b, 0, 0x2000, 0x400), pattern(1, 0x400))
        # Every page of the three children is free again: the parent
        # owns its seven and b's two.
        self.assertEqual(len(self.owned(z, 0)), 9)
        self.assertTrue(set(self.image(z, 0)[:7]) <= set(self.owned(z, 0)))
        self.assertEqual(cached(z), self.image_addr(0))

    def test_exec_without_pages_is_refused_whole(self):
        z = self.boot()
        while self.free_pages(z) >= 7:
            self.alloc(z, 0xE000)
        owners = self.owners(z)
        states = self.states(z)
        self.fails(z, EXEC, le16(0x0600) + le16(1) + le16(0) + le16(0),
                   ENOSPC)
        self.assertEqual(self.owners(z), owners)
        self.assertEqual(self.states(z), states)
        # All or none: a larger object than what is free takes nothing.
        free = self.free_pages(z)
        self.fails(z, ALLOC, le16((free + 1) * PAGE) + le16(0), ENOSPC)
        self.assertEqual(self.free_pages(z), free)


class TestObjects(ProcessFixtureCase):
    def test_data_survives_and_is_correct_through_read_and_write(self):
        z = self.boot()
        a = self.alloc(z, 20000)                       # three pages
        record = 0x0700
        self.ok(z, INFO, le16(a) + le16(record))
        self.assertEqual(self.get(z, record, 8),
                         le16(20000) + le16(0x6000) + bytes([0, 0, 1, 0]))
        # Across a caller page boundary (3000h) and an object page
        # boundary (offset 2000h).
        data = pattern(5, 0x400)
        self.write(z, a, 0x1F00, 0x2F00, data)
        self.write(z, a, 0x5C00, 0x6000, pattern(6, 0x400))   # last page
        b = self.alloc(z, 0x3000)
        self.write(z, b, 0, 0x1000, pattern(7, 0x3000))
        self.assertEqual(self.read(z, a, 0x1F00, 0x5000, 0x400), data)
        self.assertEqual(self.read(z, a, 0x5C00, 0x7000, 0x400),
                         pattern(6, 0x400))
        self.assertEqual(self.read(z, b, 0, 0x1000, 0x3000),
                         pattern(7, 0x3000))
        self.assert_program_context(z, 0)
        self.assertEqual(cached(z), self.image_addr(0))

    def test_invalid_handles_and_ranges_are_refused(self):
        z = self.boot()
        a = self.alloc(z, 0x2000)
        for handle in (0, 0x1FF, 0x200, a ^ 0x0F):
            with self.subTest(handle=handle):
                self.fails(z, FREE, le16(handle), EINVAL)
                self.fails(z, READ, le16(handle) + le16(0) + le16(0x1000)
                           + le16(1) + HIGH, EINVAL)
        io = le16(a)
        for offset, buffer, length in ((0, 0x1000, 0x2001),
                                       (0x2000, 0x1000, 1),
                                       (0x2001, 0x1000, 0),
                                       (0x1FFF, 0x1000, 2),
                                       (0, 0xDF00, 0x101),
                                       (0, 0x0080, 1),
                                       (0, 0xFFF0, 0x20)):
            with self.subTest(offset=offset, buffer=buffer, length=length):
                self.fails(z, READ, io + le16(offset) + le16(buffer) +
                           le16(length) + HIGH, EINVAL)
                self.fails(z, WRITE, io + le16(offset) + le16(buffer) +
                           le16(length) + HIGH, EINVAL)
        self.fails(z, INFO, le16(a) + le16(0xDFFC), EINVAL)
        for size, flags, error in ((0, 0, EINVAL), (0x100, UNKNOWN_FLAG, EINVAL),
                                   (0x2000, INVALID_ALLOC_FLAG, EINVAL),
                                   (0xE001, 0, ENOSPC)):
            with self.subTest(size=size, flags=flags):
                self.fails(z, ALLOC, le16(size) + le16(flags), error)
        self.fails(z, SEG_INFO, bytes(4), EINVAL)        # no segment 0
        # The single-window calls do not exist on this board.
        for number in UNASSIGNED_CALLS:
            with self.subTest(number=number):
                self.fails(z, number, le16(a) + le16(0), ENOSYS)
        # A foreign handle: the parent's object is not the child's.
        self.exec_child(z)
        self.fails(z, FREE, le16(a), EINVAL)
        self.fails(z, READ, le16(a) + le16(0) + le16(0x1000) + le16(1) + HIGH,
                   EINVAL)
        self.exit(z, 0)
        self.ok(z, FREE, le16(a))


class ViewCase(ProcessFixtureCase):
    """Zones and views from the program's side."""

    def plan(self, z, pid, zones=(ZONE1, ZONE2, 0, 0)):
        """Give `pid` a zone plan (the loader's row, written here)."""
        row = self.slot(z, pid) + 37
        z.phys[row:row + 4] = bytes(zones)

    def zoned(self):
        z = self.boot()
        self.plan(z, 0)
        return z

    def prepare_block(self, handle, offset, zone, length):
        return (le16(handle) + le16(offset & 0xFFFF) +
                bytes([offset >> 16, zone]) + le16(length) + bytes(4))

    def prepare(self, z, handle, offset, zone, length):
        """(view id, address, span)."""
        view = self.ok(z, PREPARE,
                       self.prepare_block(handle, offset, zone, length))
        out = self.get(z, ARGS + 8, 4)
        self.assertTrue(0 < view < 0x80)
        return view, out[0] | out[1] << 8, out[2] | out[3] << 8

    def pool(self, z, pid=None):
        at = self.view_base(z, pid)
        return bytes(z.phys[at:at + VIEW_SIZE * VIEW_MAX])

    def record(self, z, view, pid=None):
        at = self.view_base(z, pid) + VIEW_SIZE * (view >> 3)
        return bytes(z.phys[at:at+VIEW_SIZE])

    def vector(self, z, op, view):
        """RST 28h with H = op, L = view: (carry, A, HL)."""
        z.h, z.l = op, view
        z.pc = self.sym("p_rst")
        z.iff1 = z.iff2 = True
        self.run_to(z, ("p_rst_done",))
        self.assertTrue(z.iff1)
        return z.f & 1, z.a, z.h << 8 | z.l

    def shows(self, z, op, view, entries):
        """The operation succeeds and changes only `entries`."""
        before = hardware(z)
        self.assertEqual(self.vector(z, op, view)[::2], (0, 0))
        changed = {r for r in range(17) if hardware(z)[r] != before[r]}
        self.assertTrue(changed <= set(entries), changed)
        self.assertEqual(mirror(z), hardware(z))

    def refused(self, z, op, view, error):
        state = (hardware(z), mirror(z), cached(z), self.pool(z))
        self.assertEqual(self.vector(z, op, view), (1, error, 0))
        self.assertEqual((hardware(z), mirror(z), cached(z), self.pool(z)),
                         state)

    def write_at(self, z, handle, offset, buffer, data):
        self.put(z, buffer, data)
        self.ok(z, WRITE, le16(handle) + le16(offset & 0xFFFF) +
                le16(buffer) + le16(len(data)) + bytes([offset >> 16, 0]))

    def tops(self, z, pid):
        return self.field(z, pid, 41, 4)

    def live(self, z, pid):
        """The live records of `pid`: {index: generation and flags}."""
        pool = self.pool(z, pid)
        return {i: pool[i * VIEW_SIZE] for i in range(VIEW_MAX)
                if pool[i * VIEW_SIZE] & 7}

    def bank(self, z):
        """The working bank as the program sees it, and its mirrors."""
        return hardware(z)[8:17], mirror(z)[8:17]

    def take_irq(self, z):
        """CTC3's interrupt while the program idles (an RT tick taken
        first runs its whole handler, nine instructions)."""
        z.pc = self.sym("p_idle")
        z.iff1 = z.iff2 = True
        z.assert_int(CTC3_VECTOR)
        for _ in range(16):
            z.step()
            if not z.int_pending:
                return
        self.fail("the interrupt was not accepted")

    def arm_event(self, z, pid):
        """One pending event for `pid` (a subscription row as NOTIFY
        leaves it) delivered to p_event."""
        row = kphys(self.sym("_kos_event_table"))
        t = self.sym("p_event")
        z.phys[row:row + 6] = bytes([pid + 1, 1, 1, 0, 0, 0])
        binding = self.slot(z, pid) + 99
        z.phys[binding:binding+6] = le16(t) + bytes([0, 0, self.image(z, pid)[0], 0])
        z.phys[kphys(self.sym("_kos_event_maybe"))] = 1

    def event_return(self, z, stops):
        z.a = EVENT_RETURN
        z.pc = self.sym("p_call")
        z.iff1 = z.iff2 = True
        return self.run_to(z, stops)


class TestScheduling(ViewCase):
    """Drive the linked production queue and capture code from real RSTs."""

    def start_job(self, z, flags=0):
        pid = self.running(z)
        request = le16(0x600) + le16(1) + bytes(4) + bytes([flags]) + bytes(4)
        self.call(z, START, request, stops=("p_idle", "p_return"))
        if pid == self.running(z):
            self.assertFalse(z.f & 1, z.a)
            return self.get(z, ARGS, 5)
        child = self.running(z)
        self.assertTrue(flags & 4)
        return bytes([child]) + self.field(z, child, 58, 4)

    def turn(self, z):
        self.call(z, WAIT, bytes(5) + b"\x06", stops=("p_idle", "p_return"))
        return self.running(z)

    def tick(self, z):
        # The interrupt response must issue a RETI even on a switch.
        original = z.pc
        z.iff1 = z.iff2 = True
        z.ei_delay = 0
        z.assert_int(4)
        # As in take_irq(), the 40 kHz NMI may have priority over IM2.
        # Allow only that handler to intervene before accepting this tick.
        for _ in range(16):
            z.step()
            if not z.int_pending:
                break
        self.assertFalse(z.int_pending)
        self.assertEqual(z.pc, self.sym("irq_ctc2_stub"))
        reti = 0
        for _ in range(8000):
            if z.pc in (original, self.sym("p_idle"), self.sym("p_return")) and z.mapper.dat_bank:
                break
            ack = z.rd(z.pc) == 0xed and z.rd(z.pc+1) == 0x4d
            nmi = z.nmi_count
            z.step()
            if ack and z.nmi_count == nmi:
                reti += 1
        else:
            self.fail(f"timer never resumed at {z.pc:04x}")
        self.assertEqual(reti, 1)
        self.assertTrue(z.iff1)
        return self.running(z)

    def test_publication_poll_collection_and_reuse(self):
        z = self.boot()
        owners = self.owners(z)
        token = self.start_job(z)
        self.assertEqual(token, bytes([1, 1, 0, 0, 0]))
        self.assertEqual(self.field(z, 1, 81, 2), bytes(2))
        self.fails(z, WAIT, token + b"\1", 9)
        self.assertEqual(self.turn(z), 1)
        self.fails(z, WAIT, token + b"\1", EINVAL)
        self.exit(z, 0xffff)
        self.assertEqual(self.owners(z), owners)
        self.assertEqual(self.states(z)[1], 5)
        self.assertEqual(self.ok(z, WAIT, token + b"\1"), 65535)
        self.fails(z, WAIT, token + b"\0", 0x15)
        fresh = self.start_job(z)
        self.assertEqual(token[0], fresh[0])
        self.assertNotEqual(token, fresh)
        self.fails(z, WAIT, token + b"\1", 0x15)

    def test_armed_and_already_advanced_sequence(self):
        for arm in (False, True):
            z = self.boot()
            self.ok(z, WAIT, bytes(5) + b"\4")
            observed = self.get(z, ARGS, 5)
            token = self.start_job(z)
            if arm:
                self.call(z, WAIT, observed + b"\3", stops=("p_idle",))
            else:
                self.assertEqual(self.turn(z), 1)
            self.exit(z, 23)
            if not arm:
                self.ok(z, WAIT, observed + b"\3")
            self.assertEqual(self.running(z), 0)
            self.assertEqual(self.kbytes(z, "_process_input", 1), bytes(1))
            self.assertEqual(self.ok(z, WAIT, token + b"\0"), 23)
            self.ok(z, WAIT, bytes(5) + b"\4")
            self.assertEqual(self.get(z, ARGS, 5), bytes([0, 1, 0, 0, 0]))

    def test_root_loss_drains_survivor_and_abandoned_completion(self):
        z = self.boot()
        self.start_job(z)
        self.assertEqual(self.turn(z), 1)
        self.exit(z, 23)
        self.assertEqual(self.states(z)[1], 5)
        self.start_job(z)
        self.call(z, EXIT, le16(0xa512), stops=("p_idle", "_t_launcher_done"))
        self.assertEqual(self.running(z), 2)
        self.assertEqual(self.states(z)[:3], bytes([0, 0, 1]))
        self.assertEqual(self.field(z, 2, 53, 1), b"\xff")
        self.assertEqual(self.kword(z, "_process_last_status"), 0xa512)
        self.assertEqual(self.tick(z), 2)
        # The survivor may finish, but nothing new starts meanwhile.
        self.call(z, START, le16(0x600) + le16(1) + bytes(9),
                  stops=("p_idle", "p_return"))
        self.assertEqual((z.f & 1, z.a, self.running(z)), (1, 4, 2))
        self.assertEqual(self.states(z)[:3], bytes([0, 0, 1]))
        self.call(z, EXIT, le16(42), stops=("_t_launcher_done",))
        self.assertEqual(self.kword(z, "_process_test_launcher_status"), 0xa512)
        self.assertFalse(any(self.states(z)))

    def test_exclusive_entry_fault_restores_peers(self):
        from simcore.core import Profile
        z = self.boot()
        peer = self.start_job(z)
        owners = self.owners(z)
        leader = self.start_job(z, 4)
        self.assertEqual((leader[0], self.running(z)), (2, 2))
        for _ in range(3):
            self.start_job(z)
        self.assertEqual(self.running(z), leader[0])
        self.assertEqual(self.tick(z), leader[0])
        z.pc = self.sym("p_ret")
        profile = Profile(z, 1).attach()
        profile.state.enabled = 1
        start = z.tstates
        self.run_to(z, ("_process_abort",))
        z.assert_int(4)
        self.run_to(z, ("irq_ctc2_stub",))
        during_cleanup = self.running(z) == 255
        self.run_to(z, ("p_return", "p_idle"))
        print("exclusive entry fault", z.tstates-start, "T, longest mask",
              profile.state.mask_worst, "T, IRQs", profile.state.irq_takes)
        self.assertTrue(during_cleanup)
        self.assertLess(profile.state.mask_worst, 64000)
        self.assertEqual(profile.state.irq_takes, 1)
        self.assertEqual(self.owners(z), owners)
        self.assertFalse(any(self.states(z)[3:]))
        self.assertEqual(self.tick(z), self.running(z))
        if self.running(z) == peer[0]:
            self.assertEqual(self.turn(z), 0)
        self.assertEqual(self.ok(z, WAIT, leader + b"\1"), EFAULT)
        self.assertEqual(self.turn(z), peer[0])

    def killed(self, z, token, owners, turns=1):
        """Let each victim take its turn. Only the ordinary status remains."""
        for _ in range(turns):
            self.assertEqual(self.turn(z), 0)
        self.assertEqual(self.states(z)[token[0]], 5)
        self.assertEqual(self.owners(z), owners)
        self.fails(z, WAIT, token + KILL, ESTALE)
        self.assertEqual(self.ok(z, WAIT, token + b"\1"), KILLED)
        self.fails(z, WAIT, token + KILL, ESTALE)
        self.assertEqual(self.kbytes(z, "_kos_event_table", 1), b"\0")
        self.assertEqual(self.kbytes(z, "_kos_event_sleeping", 4), bytes(4))
        self.assert_program_context(z, 0)

    def test_kill_in_every_state(self):
        def fresh(z): pass

        def preempted(z):
            self.assertEqual(self.turn(z), 1)
            self.assertEqual([self.tick(z) for _ in range(3)], [1, 1, 0])

        def wait(op):
            def run(z):
                self.assertEqual(self.turn(z), 1)
                self.ok(z, WAIT, bytes(5) + b"\4")
                self.call(z, WAIT, self.get(z, ARGS, 5) + op)
            return run

        def events(z):
            self.assertEqual(self.turn(z), 1)
            self.subscribe_waiter(z, 1)
            self.call(z, WAIT, bytes(5) + b"\x09")
            self.assertEqual(self.kbytes(z, "_kos_event_sleeping", 1), b"\2")

        def masked(z):
            self.assertEqual(self.turn(z), 1)
            self.ok(z, WAIT, bytes(5) + b"\4")
            self.put(z, ARGS + 5, b"\2")
            z.pc, z.a, z.hl = self.sym("p_call"), WAIT, ARGS
            z.iff1 = z.iff2 = False
            self.run_to(z, ("p_return",))

        def handler(z):
            self.assertEqual(self.turn(z), 1)
            self.arm_event(z, 1)
            self.take_irq(z)
            self.run_to(z, ("p_event",))
            z.pc = self.sym("p_idle")
            self.assertEqual([self.tick(z) for _ in range(3)], [1, 1, 0])

        def pending(z):
            # A callback that waits for the victim must never be delivered.
            preempted(z)
            self.arm_event(z, 1)

        def objects(z):
            self.assertEqual(self.turn(z), 1)
            self.plan(z, 1)
            h = self.alloc(z, PAGE)
            v, _, _ = self.prepare(z, h, 0, 1, PAGE)
            self.shows(z, OPEN, v, (9,))
            z.sp = 0x1234               # a wild stack is not used either
            self.assertEqual([self.tick(z) for _ in range(3)], [1, 1, 0])

        for case in (fresh, preempted, wait(b"\2"), wait(b"\3"), events, masked,
                     handler, pending, objects):
            with self.subTest(case=case.__name__):
                z = self.boot()
                owners = self.owners(z)
                token = self.start_job(z)
                case(z)
                self.assertEqual(self.running(z), 0)
                self.ok(z, WAIT, token + KILL)
                self.assertEqual((self.running(z), self.states(z)[1]), (0, 3))
                self.assertEqual(self.kbytes(z, "_process_input", 1), b"\0")
                self.ok(z, WAIT, token + KILL)      # again changes nothing
                self.killed(z, token, owners)

    def test_kill_takes_living_descendants(self):
        for sleeping in (False, True):          # either one may end first
            with self.subTest(sleeping=sleeping):
                z = self.boot()
                owners = self.owners(z)
                token = self.start_job(z)
                self.assertEqual(self.turn(z), 1)
                child = self.start_job(z)
                self.call(z, WAIT, child + b"\0", stops=("p_idle", "p_return"))
                while self.running(z) != 2:
                    self.turn(z)
                if sleeping:
                    self.ok(z, WAIT, bytes(5) + b"\4")
                    self.call(z, WAIT, self.get(z, ARGS, 5) + b"\3")
                else:
                    self.turn(z)
                self.assertEqual(self.running(z), 0)
                self.assertEqual(self.states(z)[1], 4)
                self.ok(z, WAIT, token + KILL)
                self.assertEqual(self.states(z)[1:3], b"\3\3")
                while self.states(z)[2] or self.states(z)[1] != 5:
                    self.assertEqual(self.turn(z), 0)
                self.killed(z, token, owners, 0)
                self.assertFalse(any(self.states(z)[1:]))

    def test_kill_spares_orphans_and_the_parent(self):
        z = self.boot()
        token = self.start_job(z)
        self.assertEqual(self.turn(z), 1)
        middle = self.start_job(z)
        while self.running(z) != 2:
            self.turn(z)
        orphan = self.start_job(z)
        self.exit(z, 0)
        self.assertEqual(self.field(z, 3, 53, 1), b"\xff")
        while self.running(z) != 1:
            self.turn(z)
        self.assertEqual(self.ok(z, WAIT, middle + b"\1"), 0)
        sibling = self.start_job(z)
        while self.running(z):
            self.turn(z)
        # The root cannot collect a grandchild but can end it alone.
        self.ok(z, WAIT, sibling + KILL)
        while self.states(z)[sibling[0]] != 5:
            self.turn(z)
        while self.running(z) != 1:
            self.turn(z)
        self.assertEqual(self.ok(z, WAIT, sibling + b"\1"), KILLED)
        while self.running(z):
            self.turn(z)
        self.ok(z, WAIT, token + KILL)
        while self.states(z)[1] != 5:
            self.turn(z)
        self.assertIn(self.states(z)[3], (1, 3))
        self.ok(z, WAIT, orphan + KILL) if self.running(z) != 3 else self.exit(z, 0)
        while self.states(z)[3]:
            self.turn(z)

    def test_kill_own_family_from_inside(self):
        for itself in (True, False):
            with self.subTest(itself=itself):
                z = self.boot()
                owners = self.owners(z)
                token = self.start_job(z)
                self.assertEqual(self.turn(z), 1)
                if itself:
                    self.call(z, WAIT, token + KILL)
                else:
                    child = self.start_job(z)
                    self.call(z, WAIT, child + b"\0", stops=("p_idle", "p_return"))
                    while self.running(z) != 2:
                        self.turn(z)
                    self.call(z, WAIT, token + KILL)
                self.assertEqual(self.running(z), 0)
                while self.states(z)[1] != 5 or self.states(z)[2]:
                    self.assertEqual(self.turn(z), 0)
                self.killed(z, token, owners, 0)

    def test_kill_refusals_and_exclusive_chain(self):
        z = self.boot()
        root = bytes([0]) + self.field(z, 0, 58, 4)
        self.fails(z, WAIT, root + KILL, ENOTSUP)
        self.fails(z, WAIT, b"\x20\1\0\0\0" + KILL, EINVAL)
        owners = self.owners(z)
        parked = self.start_job(z)
        outer = self.start_job(z)
        while self.running(z) != 2:
            self.turn(z)
        leader = self.start_job(z, 4)
        self.assertEqual(self.running(z), 3)
        held = self.start_job(z)
        self.fails(z, WAIT, held + KILL, 0x19)
        self.fails(z, WAIT, leader + KILL, EBUSY)
        self.fails(z, WAIT, outer + KILL, EBUSY)    # the chain is below it
        self.fails(z, WAIT, root + KILL, ENOTSUP)
        self.ok(z, WAIT, parked + KILL)
        self.assertEqual([self.tick(z) for _ in range(6)], [3] * 6)
        self.assertEqual(self.states(z)[1], 3)
        self.exit(z, 5)
        while self.states(z)[1] != 5:
            self.turn(z)
        while self.running(z) != 2:
            self.turn(z)
        self.assertEqual(self.ok(z, WAIT, leader + b"\1"), 5)
        self.exit(z, 6)
        while self.running(z):
            self.turn(z)
        self.assertEqual(self.ok(z, WAIT, parked + b"\1"), KILLED)
        self.assertEqual(self.ok(z, WAIT, outer + b"\1"), 6)
        self.assertEqual(self.owners(z), owners)

    def test_kill_tick_before_the_trap_masks(self):
        z = self.boot()
        owners = self.owners(z)
        token = self.start_job(z)
        self.ok(z, WAIT, token + KILL)
        self.call(z, WAIT, bytes(5) + b"\6", stops=("kos_process_return_trap",))
        self.assertEqual(self.running(z), 1)
        z.phys[kphys(self.sym("process_ticks"))] = 2
        z.ei_delay = 0
        z.iff1 = z.iff2 = True
        z.assert_int(4)
        z.step()
        # The trap lies in common code, where a tick defers its switch.
        self.run_to(z, ("p_return",))
        self.assertEqual((self.running(z), self.states(z)[1]), (0, 5))
        self.killed(z, token, owners, 0)

    def test_kill_cycles_return_everything(self):
        z = self.boot()
        before = self.owners(z), self.object_snapshot(z)[2]
        for i in range(100):
            token = self.start_job(z)
            self.assertEqual(self.turn(z), 1)
            self.alloc(z, 0x4800)
            if i % 2:
                self.assertEqual([self.tick(z) for _ in range(3)], [1, 1, 0])
            else:
                self.ok(z, WAIT, bytes(5) + b"\4")
                self.call(z, WAIT, self.get(z, ARGS, 5) + b"\3")
            self.ok(z, WAIT, token + KILL)
            self.killed(z, token, before[0])
        self.assertEqual(self.object_snapshot(z)[2], before[1])

    # ---- notification reasons ------------------------------------------
    def any_block(self, mask, ticks=0xffff, tag=0, flags=0, reserved=0):
        return bytes([tag, mask]) + le16(ticks) + bytes([flags, 16]) + le16(reserved)

    def sleep_any(self, z, mask, stops=("p_idle", "p_return"), **fields):
        self.call(z, WAIT, self.any_block(mask, **fields), stops=stops)

    def mail(self, z, token, bits):
        return self.ok(z, WAIT, token + b"\x0f" + bytes([bits]))

    def pending(self, z, pid, name="_ev_pending"):
        return self.kbytes(z, name, 1, pid)[0]

    def test_self_names_the_caller(self):
        z = self.boot()
        token = self.start_job(z)
        self.assertEqual(self.turn(z), 1)
        self.ok(z, WAIT, b"\xee" * 5 + b"\x0d")
        self.assertEqual(self.get(z, ARGS, 5), token)

    def test_mask_latches_before_and_wakes_after_arming(self):
        for early in (True, False):
            with self.subTest(early=early):
                z = self.boot()
                token = self.start_job(z)
                if early:
                    self.mail(z, token, 0x30)
                    self.mail(z, token, 0x90)
                    self.assertEqual(self.pending(z, 1), 0xb0)
                self.assertEqual(self.turn(z), 1)
                self.sleep_any(z, 0x50)
                if early:       # returned at once, without a switch
                    self.assertEqual((self.running(z), z.f & 1, z.hl), (1, 0, 0x10))
                    self.assertEqual(self.pending(z, 1), 0xa0)
                    continue
                self.assertEqual((self.running(z), self.states(z)[1]), (0, 4))
                self.mail(z, token, 0xa0)       # not selected, sleep on
                self.assertEqual(self.states(z)[1], 4)
                self.ok(z, WAIT, token + b"\5")  # the older NOTIFY neither
                self.assertEqual(self.states(z)[1], 4)
                self.mail(z, token, 0x70)
                self.assertEqual(self.states(z)[1], 3)
                self.mail(z, token, 0x40)       # too late for this return
                self.assertEqual(self.turn(z), 1)
                self.assertEqual((z.f & 1, z.hl), (0, 0x50))
                self.assertEqual(self.pending(z, 1), 0xe0)
                self.assertEqual(self.ok(z, WAIT, self.any_block(0xf0, 0)), 0xe0)
                self.assertEqual(self.ok(z, WAIT, self.any_block(0xf0, 0)), 0)

    def test_mask_child_and_exact_wait(self):
        for ends_first in (True, False):
            with self.subTest(ends_first=ends_first):
                z = self.boot()
                token = self.start_job(z)
                if ends_first:
                    self.assertEqual(self.turn(z), 1)
                    self.exit(z, 23)
                    self.assertEqual(self.ok(z, WAIT, self.any_block(2)), 2)
                else:
                    self.sleep_any(z, 2)
                    self.assertEqual(self.running(z), 1)
                    self.exit(z, 23)
                    self.assertEqual((self.running(z), z.f & 1, z.hl), (0, 0, 2))
                self.assertEqual(self.ok(z, WAIT, token + b"\1"), 23)
                # The exact wait returns the status and leaves the reason.
                token = self.start_job(z)
                self.call(z, WAIT, token + b"\0", stops=("p_idle",))
                self.exit(z, 0xffff)
                self.assertEqual((self.running(z), z.hl), (0, 0xffff))
                self.assertEqual(self.ok(z, WAIT, self.any_block(2, 0)), 2)

    def test_new_notify_leaves_token_waits_asleep(self):
        z = self.boot()
        token = self.start_job(z)
        self.assertEqual(self.turn(z), 1)
        self.ok(z, WAIT, bytes(5) + b"\4")
        self.call(z, WAIT, self.get(z, ARGS, 5) + b"\2")
        self.mail(z, token, 0x10)
        self.assertEqual((self.states(z)[1], self.pending(z, 1)), (4, 0x10))
        self.ok(z, WAIT, token + b"\5")
        self.assertEqual(self.turn(z), 1)
        self.assertEqual(self.ok(z, WAIT, self.any_block(0x10)), 0x10)

    def test_mask_refusals_change_nothing(self):
        z = self.boot()
        token = self.start_job(z)
        for block, error in (
                (self.any_block(0), EINVAL), (self.any_block(8), EINVAL),
                (self.any_block(0x10, flags=1), EINVAL), (self.any_block(0x10, tag=5), EINVAL),
                (self.any_block(1, flags=2), EINVAL), (self.any_block(1, reserved=256), EINVAL),
                (self.any_block(1, tag=33), EINVAL), (self.any_block(1, flags=1), EINVAL),
                (b"\x20" + token[1:] + b"\x0e", EINVAL),
                (self.any_block(0x10, 0x8000), EINVAL), (self.any_block(0x10, 0xfffe), EINVAL),
                (token + b"\x0f\0", EINVAL), (token + b"\x0f\x18", EINVAL),
                (token[:1] + b"\x07" + token[2:] + b"\x0f\x10", ESTALE),
                (b"\x20" + token[1:] + b"\x0f\x10", EINVAL)):
            with self.subTest(block=block.hex()):
                self.fails(z, WAIT, block, error)
                self.assertEqual(self.pending(z, 1), 0)
        self.assertEqual(self.ok(z, WAIT, self.any_block(0, 0)), 0)
        self.assertEqual(self.turn(z), 1)
        self.exit(z, 0)
        self.fails(z, WAIT, token + b"\x0f\x10", ESTALE)

    def test_long_block_boundaries(self):
        z = self.boot()
        token = self.start_job(z)
        for block, last in ((token + b"\x0f\x10", 0x1ff9), (self.any_block(0x10, 0), 0x1ff8),
                            (bytes(5) + b"\x0d", 0x1ffa)):
            for at in (last, last + 1):
                self.put(z, at, block[:0x2000 - at])
                z.a, z.hl, z.pc = WAIT, at, self.sym("p_call")
                z.iff1 = z.iff2 = True
                self.run_to(z, ("p_return",))
                self.assertEqual((z.f & 1, z.a if at > last else 0),
                                 (at > last, EINVAL if at > last else 0), hex(at))
        self.assertEqual(self.pending(z, 1), 0x10)

    def test_mask_input_hint_recovery_and_mail(self):
        for cause in ("ready", "hint", "retry", "mail"):
            with self.subTest(cause=cause):
                z = self.boot()
                token = self.start_job(z)
                self.assertEqual(self.turn(z), 1)
                hint = kphys(self.sym("_process_test_hints"))
                self.wait_route(z, 1, 2, 4)
                if cause == "ready":
                    z.phys[hint] = 4
                    self.sleep_any(z, 0x11)
                    self.assertEqual((self.running(z), z.hl), (1, 1))
                    continue
                self.assertEqual(self.ok(z, WAIT, self.any_block(0x11, 0)), 0)
                self.sleep_any(z, 0x11)
                self.assertEqual((self.running(z), self.states(z)[1]), (0, 4))
                self.assertNotEqual(self.kbytes(z, "_process_input", 1), b"\0")
                expected = 1
                if cause == "hint":
                    z.phys[hint] = 4
                    self.tick(z)
                elif cause == "retry":
                    for _ in range(63):
                        self.tick(z)
                    self.assertEqual(self.states(z)[1], 4)
                    self.tick(z)
                else:
                    self.mail(z, token, 0x10)
                    expected = 0x10
                z.phys[hint] = 0
                self.assertEqual(self.kbytes(z, "_process_input", 1), b"\0")
                while self.running(z) != 1:
                    self.turn(z)
                self.assertEqual((z.f & 1, z.hl), (0, expected))
                self.assertEqual(self.pending(z, 1), 0)

    def test_mask_input_admission(self):
        z = self.boot()
        self.wait_route(z, 0, 2, 4)
        self.put(z, ARGS, self.any_block(0x11, 0))
        z.a, z.hl, z.pc = WAIT, ARGS, self.sym("p_call")
        z.iff1 = z.iff2 = False
        self.run_to(z, ("p_return",))
        self.assertEqual((z.f & 1, z.a), (1, EBUSY))
        self.arm_event(z, 0)
        self.take_irq(z)
        self.run_to(z, ("p_event",))
        self.call(z, WAIT, self.any_block(1, 0))
        self.assertEqual((z.f & 1, z.a), (1, EBUSY))
        self.assertEqual(self.ok(z, WAIT, self.any_block(0x10, 0)), 0)

    def test_mask_with_pointer(self):
        for level in (77, 76):
            with self.subTest(level=level):
                z = self.boot()
                self.start_job(z)
                self.assertEqual(self.turn(z), 1)
                self.wait_route(z, 1, 2, 4)
                _, tag = self.mouse_row(z, 1, level=level)
                self.sleep_any(z, 0x11, flags=1)
                self.assertEqual((self.running(z), self.states(z)[1]), (0, 4))
                self.assertEqual(self.kbytes(z, "_input_mouse_tag", 1), bytes([tag]))
                if level == 77:
                    for _ in range(70):         # an empty retry stays inside
                        self.tick(z)
                    self.assertEqual(self.states(z)[1], 4)
                    z.phys[kphys(self.sym("_process_test_hints"))] = 128
                    self.tick(z)
                else:
                    for _ in range(3):
                        self.tick(z)
                self.assertIn(self.states(z)[1], (1, 3))
                z.phys[kphys(self.sym("_process_test_hints"))] = 0
                while self.running(z) != 1:
                    self.turn(z)
                self.assertEqual(z.hl, 1)

    def test_mask_ignores_callbacks(self):
        z = self.boot()
        token = self.start_job(z)
        self.assertEqual(self.turn(z), 1)
        self.subscribe_waiter(z, 1)
        self.sleep_any(z, 0x10)
        self.assertEqual(self.states(z)[1], 4)
        self.assertEqual(self.kbytes(z, "_kos_event_sleeping", 4), bytes(4))
        self.call(z, WAIT, bytes(5) + b"\4", stops=("_kos_syscall_success",))
        self.post_once(z, 3)
        self.run_to(z, ("p_return",))
        for _ in range(4):
            self.tick(z)
        self.assertEqual(self.states(z)[1], 4)
        self.mail(z, token, 0x10)
        self.assertEqual(self.states(z)[1], 3)

    def test_mask_parked_kill_and_reuse(self):
        for selected in (0x10, 0x11):
            with self.subTest(selected=selected):
                z = self.boot()
                owners = self.owners(z)
                token = self.start_job(z)
                self.assertEqual(self.turn(z), 1)
                self.sleep_any(z, selected)
                leader = self.start_job(z, 4)
                self.assertEqual(leader[0], 2)
                self.mail(z, token, 0x10)       # recorded, still parked
                self.assertEqual([self.tick(z) for _ in range(6)], [2] * 6)
                self.exit(z, 0)
                while self.running(z) != 1:
                    self.turn(z)
                self.assertEqual(z.hl & 0x10, 0x10)
                self.sleep_any(z, selected)
                self.mail(z, token, 0x20)
                self.ok(z, WAIT, leader + b"\1")
                self.ok(z, WAIT, token + KILL)
                self.assertEqual(self.kbytes(z, "_process_input", 1), b"\0")
                self.killed(z, token, owners)
                again = self.start_job(z)
                self.assertEqual(again[0], 1)
                self.assertEqual((self.pending(z, 1), self.pending(z, 1, "_ev_wait_mask")),
                                 (0, 0))
                self.fails(z, WAIT, token + b"\x0f\x10", ESTALE)

    def alive(self, z, token):
        return self.ok(z, WAIT, token + b"\x0e")

    def test_alive_and_death(self):
        z = self.boot()
        owners = self.owners(z)
        watcher = self.start_job(z)
        self.assertEqual(self.turn(z), 1)
        self.sleep_any(z, 4)
        client = self.start_job(z)
        self.assertEqual((self.alive(z, client), self.alive(z, watcher)), (1, 1))
        self.assertEqual(self.alive(z, client[:1] + b"\x77" + client[2:]), 0)
        self.ok(z, WAIT, client + KILL)
        # Marked is not ended: it still owns its resources.
        self.assertEqual((self.alive(z, client), self.states(z)[1]), (1, 4))
        while self.running(z) != 1:
            self.turn(z)
        self.assertEqual((z.f & 1, z.hl), (0, 4))
        self.assertEqual(self.states(z)[2], 5)      # status not collected yet
        self.assertEqual(self.alive(z, client), 0)
        self.sleep_any(z, 4)
        self.assertEqual(self.ok(z, WAIT, client + b"\1"), KILLED)
        self.assertEqual(self.states(z)[1], 4)      # collecting is no second end
        # The next program in the same slot is another one, without old mail.
        again = self.start_job(z)
        self.assertEqual(again[0], client[0])
        self.assertEqual((self.alive(z, client), self.alive(z, again)), (0, 1))
        self.assertEqual(self.pending(z, again[0]), 0)
        self.ok(z, WAIT, again + KILL)
        self.ok(z, WAIT, watcher + KILL)
        while self.states(z)[1] != 5 or self.states(z)[2] != 5:
            self.turn(z)
        while self.running(z):
            self.turn(z)
        self.assertEqual(self.ok(z, WAIT, self.any_block(6, 0)), 6)
        self.ok(z, WAIT, again + b"\1")
        self.ok(z, WAIT, watcher + b"\1")
        self.assertEqual(self.owners(z), owners)

    def test_death_reaches_parent_with_child_and_parked(self):
        z = self.boot()
        token = self.start_job(z)
        self.sleep_any(z, 6)
        self.exit(z, 9)
        self.assertEqual((self.running(z), z.hl), (0, 6))
        self.assertEqual(self.ok(z, WAIT, token + b"\1"), 9)
        watcher = self.start_job(z)
        self.assertEqual(self.turn(z), 1)
        self.sleep_any(z, 4)
        self.start_job(z, 4)
        self.assertEqual(self.running(z), 2)
        self.exit(z, 0)
        while self.running(z) != 1:
            self.turn(z)
        self.assertEqual(z.hl, 4)

    def clock(self, z, value=None):
        at = kphys(self.sym("_process_clock"))
        if value is not None:
            z.phys[at:at + 2] = le16(value)
        return int.from_bytes(z.phys[at:at + 2], "little")

    def test_limits_end_on_their_tick(self):
        for start in (0, 0xff80, 0x7ff0):
            for limit in (1, 2, 64, 255, 256, 300, 700):
                for selected in (0, 0x11):
                    with self.subTest(start=start, limit=limit, selected=selected):
                        z = self.boot()
                        token = self.start_job(z)
                        self.assertEqual(self.turn(z), 1)
                        self.clock(z, start)
                        self.sleep_any(z, selected & 0xf0, ticks=limit)
                        armed = self.clock(z)
                        for i in range(limit - 1):
                            self.tick(z)
                        self.assertEqual(self.states(z)[1], 4)
                        if selected:
                            self.mail(z, token, 0x20)       # not selected
                            self.assertEqual(self.states(z)[1], 4)
                        self.tick(z)
                        self.assertEqual((self.clock(z) - armed) & 0xffff, limit)
                        self.assertIn(self.states(z)[1], (1, 3))
                        self.assertEqual(self.kbytes(z, "_process_input", 1), b"\0")
                        while self.running(z) != 1:
                            self.turn(z)
                        self.assertEqual((z.f & 1, z.hl), (0, 8))

    def test_limit_beside_mail_input_and_other_limits(self):
        z = self.boot()
        a, b = self.start_job(z), self.start_job(z)
        self.assertEqual(self.turn(z), 1)
        self.sleep_any(z, 0x10, ticks=40)
        while self.running(z) != 2:
            self.turn(z)
        self.sleep_any(z, 0x10, ticks=0x7fff)
        self.assertEqual(self.running(z), 0)
        self.mail(z, a, 0x10)
        self.assertEqual(self.states(z)[1:3], bytes([3, 4]))
        while self.running(z) != 1:
            self.turn(z)
        self.assertEqual(z.hl, 0x10)                # in time, no TIMEOUT
        self.sleep_any(z, 0x10, ticks=0xffff)       # the old limit is gone
        for _ in range(600):
            self.tick(z)
        self.assertEqual(self.states(z)[1:3], bytes([4, 4]))
        # The recovery deadline of a keyboard wait leaves the limit alone.
        self.mail(z, a, 0x10)
        while self.running(z) != 1:
            self.turn(z)
        self.wait_route(z, 1, 2, 4)
        self.sleep_any(z, 1, ticks=30)
        for _ in range(29):
            self.tick(z)
        self.assertEqual(self.states(z)[1], 4)
        self.tick(z)
        while self.running(z) != 1:
            self.turn(z)
        self.assertEqual(z.hl, 8)
        self.sleep_any(z, 1, ticks=64)              # both on the same tick
        for _ in range(64):
            self.tick(z)
        while self.running(z) != 1:
            self.turn(z)
        self.assertEqual(z.hl, 9)

    def test_longest_limit_and_mail_after_a_late_tick(self):
        z = self.boot()
        token = self.start_job(z)
        self.assertEqual(self.turn(z), 1)
        self.sleep_any(z, 0x10, ticks=0x7fff)
        armed = self.clock(z)
        # Skip whole ticks as a long kernel visit would saturate the age.
        for passed in (300, 0x4000, 0x7ffd):
            self.clock(z, armed + passed & 0xffff)
            z.phys[kphys(self.sym("_process_age"))] = 255
            self.tick(z)
            self.assertEqual(self.states(z)[1], 4, passed)
        # The limit passes unnoticed until the mail: both are reported.
        self.clock(z, armed + 0x7fff & 0xffff)
        self.mail(z, token, 0x10)
        while self.running(z) != 1:
            self.turn(z)
        self.assertEqual(z.hl, 0x18)

    def test_parked_limit_stands_still(self):
        for mailed in (False, True):
            with self.subTest(mailed=mailed):
                z = self.boot()
                token = self.start_job(z)
                self.assertEqual(self.turn(z), 1)
                self.sleep_any(z, 0x10, ticks=50)
                for _ in range(20):
                    self.tick(z)
                self.start_job(z, 4)
                self.assertEqual(self.running(z), 2)
                for _ in range(200):
                    self.tick(z)
                self.clock(z, self.clock(z) + 0x9000 & 0xffff)   # an hour of play
                if mailed:
                    self.mail(z, token, 0x10)
                self.assertEqual(self.states(z)[1], 3 if mailed else 4)
                self.exit(z, 0)
                if not mailed:
                    # The start and exit calls themselves hold back no tick here.
                    for _ in range(29):
                        self.tick(z)
                    self.assertEqual(self.states(z)[1], 4)
                    self.tick(z)
                while self.running(z) != 1:
                    self.turn(z)
                self.assertEqual(z.hl, 0x10 if mailed else 8)

    def test_kill_ends_a_limit(self):
        z = self.boot()
        owners = self.owners(z)
        token = self.start_job(z)
        self.assertEqual(self.turn(z), 1)
        self.sleep_any(z, 0, ticks=500)
        self.assertNotEqual(self.kbytes(z, "_process_input", 1), b"\0")
        self.ok(z, WAIT, token + KILL)
        self.assertEqual(self.kbytes(z, "_process_input", 1), b"\0")
        self.killed(z, token, owners)

    def post_at_wait(self, z, block, owner, context):
        self.call(z, WAIT, block, stops=("_kos_syscall_success",))
        self.assertEqual(self.states(z)[0], 4)
        self.arm_event(z, owner)
        z.wr16(self.sym("_kos_event_table")+2, 0)
        z.wr(self.sym("_kos_event_maybe"), 0)
        self.post_once(z, context)

    def post_once(self, z, context):
        # Interrupt the armed gate before it can restore the caller. Run
        # the real post body, then restore registers like the IRQ exit.
        saved = {r: getattr(z, r) for r in REGS + ("a", "f", "h", "l", "sp", "pc")}
        z.sp -= 1
        z.wr(z.sp, context)
        z.push16(0x5ef0)
        z.pc, z.hl = self.sym("_kos_event_post"), 1
        self.assertEqual(z.run(3000, StopSet([0x5ef0]))[0], "stop")
        for reg, value in saved.items():
            setattr(z, reg, value)

    def subscribe_waiter(self, z, pid):
        self.arm_event(z, pid)
        z.phys[self.slot(z, pid) + 147] = 1
        z.phys[kphys(self.sym("_kos_event_table")) + 2] = 0
        z.phys[kphys(self.sym("_kos_event_maybe"))] = 0

    def test_one_shot_delivered_between_observe_and_arm(self):
        # A single callback must invalidate the token, even if the callback
        # ran on WATCH's own return. No CTC, peer or repeated post can rescue
        # a stale arm in this machine.
        for watch, wait in ((10, 7), (10, 8), (11, 9)):
            for during_watch in (False, True):
                z = self.boot()
                self.subscribe_waiter(z, 0)
                epoch = self.slot(z, 0) + 70
                z.phys[epoch:epoch+4] = b"\xff" * 4
                if during_watch:
                    self.call(z, WAIT, bytes(5)+bytes([watch]), stops=("_kos_syscall_success",))
                else:
                    self.ok(z, WAIT, bytes(5)+bytes([watch]))
                    self.call(z, 0x27, stops=("_kernel_syscall_dispatch",))
                observed = bytes([0]) + b"\xff" * 4
                if during_watch:
                    self.assertEqual(self.get(z, ARGS, 5), observed)
                self.post_once(z, 1)
                self.run_to(z, ("p_event",))
                self.assertEqual((z.hl, z.de), (1, 0))
                self.event_return(z, ("p_return",))
                self.assertEqual(self.get(z, ARGS, 5), observed)
                self.assertEqual(self.kword(z, "_kos_event_table", 2), 0)
                self.assertEqual(self.field(z, 0, 70, 4), bytes(4))
                self.assertEqual(self.field(z, 0, 148, 4), bytes(4))
                self.assertEqual(self.ok(z, WAIT, observed + bytes([wait])), 0)
                self.assertEqual((self.running(z), self.states(z)[0]), (0, 1))

    def test_events_sleep_without_routes_or_periodic_policy(self):
        z = self.boot()
        self.fails(z, WAIT, bytes(5)+b"\x7f", EINVAL)
        self.fails(z, WAIT, bytes(5)+b"\x09", 5)
        self.subscribe_waiter(z, 0)
        self.assertFalse(any(self.field(z, 0, 81, 2)))
        self.put(z, ARGS, bytes(5)+b"\x09")
        z.pc, z.a, z.hl = self.sym("p_call"), WAIT, ARGS
        self.assertEqual(z.run(LIMIT, halt=True)[0], "halt")
        self.assertEqual(self.kbytes(z, "_kos_event_sleeping", 4), bytes([1, 0, 0, 0]))
        stops = StopSet([self.sym(s) for s in ("_kos_service_invoke", "_input_sample", "p_return")])
        for _ in range(260):
            z.assert_int(4)
            z.step()
            self.assertEqual(z.run(LIMIT, stops, halt=True)[0], "halt")
        self.assertEqual(self.kbytes(z, "_process_input", 1), bytes(1))
        self.assertEqual(self.kbytes(z, "_process_age", 1), bytes(1))
        self.assertEqual((self.running(z), self.states(z)[0]), (255, 4))
        z.assert_int(6)
        self.run_to(z, ("_irq_dispatch",))
        self.post_once(z, 0)
        self.run_to(z, ("p_event",))
        self.assertEqual((self.running(z), z.hl, z.de), (0, 1, 0))
        self.assertEqual(self.kbytes(z, "_kos_event_sleeping", 4), bytes(4))
        self.event_return(z, ("p_return",))

    def test_saturated_input_age_skips_events_only_head(self):
        z = self.boot()
        self.start_job(z)
        self.start_job(z)
        self.subscribe_waiter(z, 0)
        self.call(z, WAIT, bytes(5)+b"\x09", stops=("p_idle",))
        self.call(z, WAIT, bytes(5)+b"\x07", stops=("p_idle",))
        self.assertEqual(self.states(z)[:3], bytes([4, 4, 1]))
        # Model a long unsafe gate. Only the keyboard owner has a deadline.
        z.phys[kphys(self.sym("_process_age"))] = 255
        self.assertEqual(self.tick(z), 2)
        self.assertEqual(self.states(z)[:3], bytes([4, 3, 1]))
        self.assertEqual(self.kbytes(z, "_process_input", 1), b"\0")
        self.assertEqual(self.kbytes(z, "_kos_event_sleeping", 1), b"\1")
        self.call(z, WAIT, bytes(5)+b"\4", stops=("_kos_syscall_success",))
        self.post_once(z, 3)
        self.run_to(z, ("p_return",))
        self.assertEqual(self.states(z)[:3], bytes([3, 3, 1]))
        self.assertEqual(self.kbytes(z, "_kos_event_sleeping", 1), b"\0")

    def test_child_completion_cannot_wake_events_only_parent(self):
        z = self.boot()
        child = self.start_job(z)
        self.start_job(z)
        self.subscribe_waiter(z, 0)
        self.call(z, WAIT, bytes(5)+b"\x09", stops=("p_idle",))
        self.assertEqual(self.running(z), 1)
        self.call(z, EXIT, le16(42), stops=("p_idle",))
        self.assertEqual(self.states(z)[:3], bytes([4, 5, 1]))
        self.assertEqual(self.field(z, 0, 148, 4), b"\1\0\0\0")
        self.assertEqual(self.kbytes(z, "_kos_event_sleeping", 1), b"\1")
        self.call(z, WAIT, bytes(5)+b"\4", stops=("_kos_syscall_success",))
        self.post_once(z, 3)
        self.run_to(z, ("p_return",))
        self.call(z, WAIT, bytes(5)+b"\6", stops=("p_event",))
        self.assertEqual((self.running(z), z.hl, z.de), (0, 1, 0))
        self.event_return(z, ("p_return",))
        self.assertEqual(self.ok(z, WAIT, child+b"\1"), 42)

    def test_event_only_park_unpark_and_notify(self):
        z = self.boot()
        sleeper = self.start_job(z)
        self.assertEqual(self.turn(z), 1)
        self.subscribe_waiter(z, 1)
        self.call(z, WAIT, bytes(5)+b"\x09")
        self.assertEqual(self.kbytes(z, "_kos_event_sleeping", 1), b"\2")
        self.ok(z, WAIT, sleeper+b"\5")
        self.assertEqual(self.states(z)[1], 4)
        self.assertEqual(self.field(z, 1, 148, 4), b"\1\0\0\0")
        leader = self.start_job(z, 4)
        self.assertEqual(leader[0], 2)
        self.assertEqual(self.kbytes(z, "_kos_event_sleeping", 1), b"\0")
        self.call(z, WAIT, bytes(5)+b"\4", stops=("_kos_syscall_success",))
        self.post_once(z, 3)
        self.run_to(z, ("p_return",))
        self.assertEqual(self.kword(z, "_kos_event_table", 4), 1)
        self.exit(z, 0)
        self.assertEqual(self.kbytes(z, "_kos_event_sleeping", 1), b"\2")
        self.assertEqual(self.kbytes(z, "_process_input", 1), b"\0")
        self.call(z, WAIT, bytes(5)+b"\4", stops=("_kos_syscall_success",))
        self.post_once(z, 1)
        self.run_to(z, ("p_return",))
        self.assertEqual((self.running(z), self.states(z)[1]), (0, 3))
        self.call(z, WAIT, bytes(5)+b"\6", stops=("p_event",))
        self.assertEqual((self.running(z), z.hl, z.de), (1, 1, 1))
        self.event_return(z, ("p_return",))
        self.exit(z, 0)
        self.assertEqual(self.kbytes(z, "_kos_event_sleeping", 4), bytes(4))

    def test_sleeping_credits_end_on_ready_and_reuse(self):
        for op in (7, 8, 9):
            z = self.boot()
            sleeper = self.start_job(z)
            self.assertEqual(self.turn(z), 1)
            self.subscribe_waiter(z, 1)
            if op == 8:
                self.mouse_row(z, 1)
            self.call(z, WAIT, bytes(5)+bytes([op]))
            self.assertEqual(self.kbytes(z, "_kos_event_sleeping", 1), b"\2")
            for expected in ((1, 0), (1, 1)):
                self.call(z, WAIT, bytes(5)+b"\4", stops=("_kos_syscall_success",))
                self.post_once(z, 1)
                self.run_to(z, ("p_return",))
                self.assertEqual(self.states(z)[1], 3)
                self.assertEqual(self.kbytes(z, "_kos_event_sleeping", 1), b"\0")
                self.assertEqual((self.kword(z, "_kos_event_table", 2),
                                  self.kword(z, "_kos_event_table", 4)), expected)
            self.call(z, WAIT, bytes(5)+b"\6", stops=("p_event",))
            self.assertEqual((z.hl, z.de), (1, 1))
            self.event_return(z, ("p_return",))
            self.exit(z, 0)
            self.ok(z, WAIT, sleeper+b"\0")
            fresh = self.start_job(z)
            self.assertEqual(fresh[0], sleeper[0])
            self.assertNotEqual(fresh, sleeper)
            self.assertEqual(self.field(z, 1, 70, 4), bytes(4))
            self.assertEqual(self.kbytes(z, "_kos_event_sleeping", 4), bytes(4))

    def test_event_debt_preserves_expiring_turn_in_gate(self):
        z = self.boot()
        self.start_job(z)
        self.subscribe_waiter(z, 0)
        self.call(z, WAIT, bytes(5)+b"\x09", stops=("p_idle",))
        self.assertEqual([self.tick(z), self.tick(z)], [1, 1])
        self.assertEqual(self.kbytes(z, "_process_input", 1), b"\0")
        self.call(z, WAIT, bytes(5)+b"\4", stops=("_kos_syscall_success",))
        self.post_once(z, 2)
        self.assertEqual(self.kbytes(z, "_process_due", 1), b"\1")
        # One CTC2 charge while the gate is unsafe. The subscriber is
        # still waiting and no other process has entered a ready list.
        z.iff1 = z.iff2 = True
        z.ei_delay = 0
        z.assert_int(4)
        z.step()
        self.run_to(z, ("_kos_syscall_success",))
        self.assertEqual(self.states(z)[:2], bytes([4, 1]))
        self.run_to(z, ("p_event", "p_return"))
        self.assertEqual((self.running(z), z.pc), (0, self.sym("p_event")))
        self.event_return(z, ("p_return",))

    def mouse_row(self, z, pid, slot=7, level=77):
        """An ordinary row with a real generation tag and the mouse class."""
        tag = slot + 32
        row = self.channel(z, pid, slot, tag, 11, 0)
        z.phys[kphys(self.sym("_ipc_ep_meta")) + 7 * 11] = 11
        z.phys[kphys(self.sym("_process_test_mouse_level"))] = level
        return row, tag

    def test_pointer_requires_selection_after_epoch_check(self):
        z = self.boot()
        request = bytes(5) + b"\x08"
        self.fails(z, WAIT, request, EINVAL)
        self.ok(z, WAIT, bytes([0, 1, 0, 0, 0, 8]))
        self.mouse_row(z, 0)
        self.mouse_row(z, 0, 8)
        self.fails(z, WAIT, request, EINVAL)
        self.assertEqual(self.kbytes(z, "_input_mouse_tag", 1), b"\0")
        self.assertEqual(self.kbytes(z, "_process_test_visits", 1), b"\0")

    def test_pointer_detaches_before_interruptible_visit(self):
        z = self.boot()
        self.start_job(z)
        _, tag = self.mouse_row(z, 0)
        self.mouse_row(z, 1, 8)
        request = bytes(5) + b"\x08"
        original = self.call(z, WAIT, request, stops=("_input_visit",))
        self.assertTrue(z.iff1)
        self.assertEqual(z.mapper.dat_bank, 0)
        self.assertEqual(self.running(z), 255)
        self.assertEqual(self.kbytes(z, "_kos_event_owner", 1), b"\0")
        self.assertEqual(self.kbytes(z, "_input_mouse_tag", 1), bytes([tag]))
        self.assertEqual(self.kbytes(z, "_process_input", 1), bytes([192]))
        self.assertEqual(self.states(z)[:2], bytes([4, 3]))
        z.assert_int(4)
        self.run_to(z, ("irq_ctc2_stub",))
        self.run_to(z, ("p_idle",))
        self.assertEqual(self.running(z), 1)
        self.assertEqual(self.kbytes(z, "_process_limit", 1), bytes([63]))
        self.assertEqual(self.kbytes(z, "process_ticks", 1), b"\0")
        self.assertEqual(self.kbytes(z, "_process_test_visits", 1), b"\1")
        self.fails(z, WAIT, request, EBUSY)
        z.phys[kphys(self.sym("_process_test_hints"))] = 128
        self.assertEqual(self.tick(z), 1)
        self.assertEqual(self.states(z)[:2], bytes([3, 1]))
        self.assertEqual(self.turn(z), 0)
        self.assertEqual({k: getattr(z, k) for k in ABI_REGS},
                         {k: original[k] for k in ABI_REGS})
        self.assertTrue(z.iff1)

    def test_one_shot_post_inside_detached_service(self):
        z = self.boot()
        self.mouse_row(z, 0)
        self.subscribe_waiter(z, 0)
        self.call(z, WAIT, bytes(5) + b"\x08", stops=("_input_visit",))
        self.assertTrue(z.iff1)
        self.assertEqual(self.kbytes(z, "_kos_event_owner", 1), b"\0")
        self.assertEqual(self.kbytes(z, "_kos_event_sleeping", 1), b"\1")
        self.post_once(z, 1)
        self.run_to(z, ("p_event",))
        self.assertEqual((self.running(z), z.hl, z.de), (0, 1, 0))
        self.event_return(z, ("p_return",))
        self.assertEqual(self.kbytes(z, "_kos_event_sleeping", 1), b"\0")
        self.assertEqual(self.kbytes(z, "_process_input", 1), b"\0")
        self.assertEqual(self.kbytes(z, "_process_test_visits", 1), b"\1")

    def test_pointer_parked_retains_tag_and_filters_until_return(self):
        z = self.boot()
        self.start_job(z)
        self.assertEqual(self.turn(z), 1)
        _, tag = self.mouse_row(z, 1)
        self.call(z, WAIT, bytes(5) + b"\x08")
        self.assertEqual(self.running(z), 0)
        self.assertEqual(self.kbytes(z, "_process_limit", 1), bytes([64]))
        leader = self.start_job(z, 4)
        self.assertEqual(self.kbytes(z, "_input_mouse_parked", 1), b"\1")
        self.assertEqual(self.kbytes(z, "_input_mouse_tag", 1), bytes([tag]))
        self.assertEqual(self.kbytes(z, "_process_test_visits", 1), b"\2")
        self.mouse_row(z, leader[0], 8)
        self.fails(z, WAIT, bytes(5) + b"\x08", EBUSY)
        z.phys[kphys(self.sym("_process_test_hints"))] = 128
        for _ in range(4):
            self.assertEqual(self.tick(z), leader[0])
            self.assertEqual(self.states(z)[1], 4)
            self.assertEqual(self.kbytes(z, "_process_input", 1), b"\0")
        self.exit(z, 0)
        self.assertEqual(self.kbytes(z, "_input_mouse_parked", 1), b"\0")
        self.assertEqual(self.kbytes(z, "_input_mouse_tag", 1), bytes([tag]))
        self.assertEqual(self.kbytes(z, "_process_test_visits", 1), b"\3")
        self.assertIn(self.states(z)[1], (1, 3))

    def test_healthy_pointer_retry_services_without_a_client_turn(self):
        z = self.boot()
        self.mouse_row(z, 0)
        self.subscribe_waiter(z, 0)
        self.put(z, ARGS, bytes(5) + b"\x08")
        z.pc, z.a, z.hl = self.sym("p_call"), WAIT, ARGS
        z.iff1 = z.iff2 = True
        self.assertEqual(z.run(LIMIT, halt=True)[0], "halt")
        # Two complete periods. The first expiry sees no pending source.
        # An event arriving during the next retry still wakes this client.
        for i in range(1, 128):
            z.assert_int(4)
            z.step()
            self.assertEqual(z.run(LIMIT, StopSet([self.sym("p_return")]), halt=True)[0], "halt")
            self.assertEqual(self.kbytes(z, "_process_test_visits", 1), bytes([1 + i // 64]))
            self.assertEqual(self.kbytes(z, "_process_age", 1), bytes([i % 64]))
            self.assertEqual(self.kbytes(z, "_kos_event_sleeping", 1), b"\1")
            self.assertEqual((self.running(z), self.states(z)[0]), (255, 4))
        z.assert_int(4)
        z.step()
        self.run_to(z, ("_input_visit",))
        self.assertTrue(z.iff1)
        self.assertEqual(self.kbytes(z, "_kos_event_owner", 1), b"\0")
        self.post_once(z, 1)
        self.run_to(z, ("p_event",))
        self.assertEqual((self.running(z), z.hl, z.de), (0, 1, 0))
        self.event_return(z, ("p_return",))
        self.assertEqual(self.kbytes(z, "_process_test_visits", 1), b"\3")
        self.assertEqual(self.kbytes(z, "_kos_event_sleeping", 1), b"\0")

    def test_pointer_idle_work_without_application_wake(self):
        z = self.boot()
        self.mouse_row(z, 0)
        self.put(z, ARGS, bytes(5) + b"\x08")
        z.pc, z.a, z.hl = self.sym("p_call"), WAIT, ARGS
        z.iff1 = z.iff2 = True
        self.assertEqual(z.run(LIMIT, halt=True)[0], "halt")
        self.assertEqual(self.kbytes(z, "_process_test_visits", 1), b"\1")
        # An unclassified level is work even when no PID is ready.
        z.phys[kphys(self.sym("_input_work"))] = 1
        z.assert_int(4)
        z.step()
        self.run_to(z, ("_input_visit",))
        self.assertEqual((self.running(z), self.states(z)[0]), (255, 4))
        self.assertTrue(z.iff1)
        self.assertEqual(z.run(LIMIT, halt=True)[0], "halt")
        self.assertEqual(self.kbytes(z, "_process_test_visits", 1), b"\2")
        self.assertEqual(self.states(z)[0], 4)
        z.phys[kphys(self.sym("_process_test_hints"))] = 128
        z.assert_int(4)
        z.step()
        self.run_to(z, ("p_return",))
        self.assertEqual(self.running(z), 0)
        self.assertEqual(self.kbytes(z, "_process_test_visits", 1), b"\2")

    def test_failed_disable_repair_follows_exclusive_world(self):
        z = self.boot()
        self.start_job(z)
        self.assertEqual(self.turn(z), 1)
        self.mouse_row(z, 1)
        z.phys[kphys(self.sym("_process_test_hints"))] = 128
        self.call(z, WAIT, bytes(5) + b"\x08")
        if not self.running(z):
            self.assertEqual(self.turn(z), 1)
        failure = kphys(self.sym("_process_test_fail_visit"))
        z.phys[failure] = 1
        self.exit(z, 0)
        z.phys[failure] = 0
        for _ in range(4):
            self.assertEqual(self.tick(z), 0)
        leader = self.start_job(z, 4)
        self.assertEqual(self.kbytes(z, "_process_input", 1), b"\1")
        self.assertEqual(self.kbytes(z, "_process_limit", 1), bytes([12]))
        for _ in range(4):
            self.assertEqual(self.tick(z), leader[0])
        self.exit(z, 0)
        self.assertEqual(self.kbytes(z, "_process_limit", 1), bytes([8]))
        for _ in range(7):
            self.assertEqual(self.tick(z), 0)
        self.assertEqual(self.kbytes(z, "_process_test_visits", 1), b"\2")
        for _ in range(3):
            self.assertEqual(self.tick(z), 0)
        self.assertEqual(self.kbytes(z, "_process_test_visits", 1), b"\3")
        self.assertEqual(self.kbytes(z, "_process_input", 1), b"\0")

    def test_pointer_normal_and_fault_cleanup_and_failed_disable(self):
        for fault in (False, True):
            z = self.boot()
            child = self.start_job(z)
            self.assertEqual(self.turn(z), 1)
            row, tag = self.mouse_row(z, 1)
            self.mouse_row(z, 0, 8)
            z.phys[kphys(self.sym("_process_test_hints"))] = 128
            self.call(z, WAIT, bytes(5) + b"\x08")
            self.assertEqual(self.kbytes(z, "_input_mouse_owner", 1), b"\2")
            if not self.running(z):
                self.assertEqual(self.turn(z), 1)
            failure = kphys(self.sym("_process_test_fail_visit"))
            z.phys[failure] = 1
            if fault:
                z.pc = self.sym("p_ret")
                self.run_to(z, ("_process_abort",))
                self.run_to(z, ("p_return",))
            else:
                self.exit(z, 0)
            self.assertEqual(self.running(z), 0)
            self.assertEqual(self.kbytes(z, "_input_mouse_owner", 1), b"\0")
            self.assertEqual(self.kbytes(z, "_input_mouse_tag", 1), b"\0")
            self.assertEqual(z.phys[row+1], 255)
            self.assertEqual(self.kbytes(z, "_process_input", 1), b"\1")
            self.assertEqual(self.kbytes(z, "_process_limit", 1), bytes([16]))
            self.assertEqual(self.kbytes(z, "_process_test_visits", 1), b"\2")
            z.phys[failure] = 0
            for _ in range(15):
                self.assertEqual(self.tick(z), 0)
            self.assertEqual(self.kbytes(z, "_process_test_visits", 1), b"\2")
            for _ in range(3):
                self.assertEqual(self.tick(z), 0)
            self.assertEqual(self.kbytes(z, "_process_test_visits", 1), b"\3")
            self.assertEqual(self.kbytes(z, "_process_input", 1), b"\0")
            self.ok(z, WAIT, child + b"\1")
            self.assertEqual(self.start_job(z)[0], 1)
            self.mouse_row(z, 1)
            self.assertEqual(self.kbytes(z, "_input_mouse_owner", 1), b"\0")

    def test_pointer_retry_behind_keyboard_across_clock_wrap(self):
        z = self.boot()
        self.start_job(z)
        self.start_job(z)
        self.wait_route(z, 0, 2, 4)
        _, tag = self.wait_route(z, 1, 2, 4, standard=False)
        self.call(z, WAIT, bytes(5)+b"\7", stops=("p_idle",))
        self.assertEqual(self.tick(z), 1)
        self.assertEqual(self.kbytes(z, "_process_limit", 1), bytes([64]))
        self.mouse_row(z, 1, level=76)
        # Head was armed a tick earlier. A direct pointer wait with the
        # same keyboard must shorten the shared deadline, even on wrap.
        self.call(z, WAIT, bytes([tag])+bytes(4)+b"\x08", stops=("p_idle",))
        # The detached visit reconciles the earlier tick before selection.
        self.assertEqual(self.kbytes(z, "_process_limit", 1), bytes([3]))
        self.assertEqual(self.kbytes(z, "_process_age", 1), bytes(1))
        z.phys[kphys(self.sym("_process_clock"))] = 254
        for _ in range(2):
            self.assertEqual(self.tick(z), 2)
            self.assertEqual(self.states(z)[:3], bytes([4, 4, 1]))
        self.assertEqual(self.tick(z), 1)
        self.assertEqual(self.kbytes(z, "_process_clock", 2), bytes([1, 1]))
        self.assertEqual(self.kbytes(z, "_process_limit", 1), bytes([60]))
        self.assertEqual(self.states(z)[:3], bytes([4, 1, 3]))

    def test_mixed_deadlines_and_saturated_age_before_new_arm(self):
        z = self.boot()
        for _ in range(3):
            self.start_job(z)
        self.wait_route(z, 0, 2, 4)
        self.mouse_row(z, 2, level=76)
        for op, limit in ((7, 64), (7, 16), (8, 3)):
            self.call(z, WAIT, bytes(5)+bytes([op]), stops=("p_idle",))
            self.assertEqual(self.kbytes(z, "_process_limit", 1), bytes([limit]))
        for _ in range(3):
            self.tick(z)
        self.assertEqual(self.states(z)[:2], bytes([4, 4]))
        self.assertEqual(self.kbytes(z, "_process_limit", 1), bytes([13]))
        for _ in range(13):
            self.tick(z)
        self.assertEqual(self.states(z)[0], 4)
        self.assertNotEqual(self.states(z)[1], 4)
        self.assertEqual(self.kbytes(z, "_process_limit", 1), bytes([48]))

        # A saturated debt in an unsafe gate is serviced before insertion.
        # The second healthy arm starts a fresh full deadline.
        z = self.boot()
        self.start_job(z)
        self.start_job(z)
        self.wait_route(z, 0, 2, 4)
        self.wait_route(z, 1, 3, 1)
        self.call(z, WAIT, bytes(5)+b"\7", stops=("p_idle",))
        self.call(z, WAIT, bytes(5)+b"\7", stops=("_kos_syscall_success",))
        z.phys[kphys(self.sym("_process_age"))] = 255
        z.phys[kphys(self.sym("_process_due"))] = 1
        self.run_to(z, ("p_idle", "p_return"))
        self.assertNotEqual(self.states(z)[0], 4)
        self.assertEqual(self.states(z)[1], 4)
        self.assertEqual(self.kbytes(z, "_process_age", 1), bytes(1))
        self.assertEqual(self.kbytes(z, "_process_limit", 1), bytes([64]))
        for _ in range(63):
            self.tick(z)
            self.assertEqual(self.states(z)[1], 4)
        self.tick(z)
        self.assertNotEqual(self.states(z)[1], 4)

    def test_longest_live_epoch_plus_another_full_retry(self):
        z = self.boot()
        self.start_job(z)
        self.start_job(z)
        self.wait_route(z, 0, 2, 4)
        self.wait_route(z, 1, 3, 1)
        self.call(z, WAIT, bytes(5)+b"\7", stops=("p_idle",))
        z.phys[kphys(self.sym("_process_age"))] = 63
        self.call(z, WAIT, bytes(5)+b"\7", stops=("p_idle",))
        self.assertEqual(self.field(z, 1, 152, 4), bytes([127, 0, 0, 0]))
        self.assertEqual(self.tick(z), 2)
        self.assertEqual(self.states(z)[:3], bytes([3, 4, 1]))
        self.assertEqual(self.kbytes(z, "_process_limit", 1), bytes([63]))

    def test_rescue_owner_excludes_only_inherited_hid(self):
        for hints, expected in ((4, (3, 4)), (4 | 16, (4, 3)),
                                (8 | 16, (3, 4)), (2, (3, 4)), (2 | 4 | 16, (3, 3))):
            with self.subTest(hints=hints):
                z = self.boot()
                self.start_job(z)
                self.start_job(z)
                self.wait_route(z, 0, 2, 4)
                _, tag = self.wait_route(z, 1, 2, 4, standard=False)
                for route in (0, tag):
                    self.call(z, WAIT, bytes([route])+bytes(4)+b"\7", stops=("p_idle",))
                z.phys[kphys(self.sym("_process_test_hints"))] = hints
                self.assertEqual(self.tick(z), 2)
                self.assertEqual(self.states(z)[:2], bytes(expected))

    def test_parked_pointer_keeps_only_remaining_retry(self):
        z = self.boot()
        self.start_job(z)
        self.assertEqual(self.turn(z), 1)
        self.mouse_row(z, 1, level=76)
        self.call(z, WAIT, bytes(5)+b"\x08")
        self.assertEqual(self.tick(z), 0)
        self.assertEqual(self.start_job(z, 4)[0], 2)
        self.assertEqual(self.kbytes(z, "_input_mouse_parked", 1), b"\1")
        self.assertEqual(self.kbytes(z, "_process_test_visits", 1), b"\2")
        for _ in range(4):
            self.assertEqual(self.tick(z), 2)
        self.assertEqual(self.kbytes(z, "_process_input", 1), bytes(1))
        self.exit(z, 0)
        self.assertEqual(self.kbytes(z, "_process_limit", 1), bytes([2]))
        self.assertEqual(self.tick(z), 0)
        self.assertEqual(self.states(z)[1], 4)
        self.assertEqual(self.tick(z), 0)
        self.assertEqual(self.states(z)[1], 3)
        self.assertEqual(self.kbytes(z, "_process_input", 1), bytes(1))
        self.assertEqual(self.tick(z), 1)

    def test_simultaneous_fallback_at_physical_process_limit(self):
        # Production reserves 24 bootstrap pages plus four for process,
        # namespace, view and reference data. This upper bound is only for
        # bare seven-page images without private tables or payloads. The
        # fixture has spare RAM and uses actual linked launches.
        from simcore.core import Profile
        count = (128 - 24 - 4) // 7
        self.assertEqual(count, 14)
        z = self.boot()
        for pid in range(1, count):
            self.assertEqual(self.start_job(z)[0], pid)
        for pid in range(count):
            self.assertEqual(self.running(z), pid)
            self.assertEqual(len(self.owned(z, pid)), 7)
            if pid < 4:
                row = kphys(self.sym("_kos_event_table")) + 6 * pid
                z.phys[row:row+6] = bytes([pid + 1, 1, 0, 0, 0, 0])
                z.phys[self.slot(z, pid) + 147] = 1 << pid
            self.put(z, ARGS, bytes(5)+b"\7")
            z.pc, z.a, z.hl = self.sym("p_call"), WAIT, ARGS
            result, _ = z.run(LIMIT, StopSet([self.sym("p_idle")]), halt=True)
            self.assertEqual(result, "halt" if pid == count-1 else "stop")
        self.assertEqual(self.states(z).count(4), count)
        self.assertEqual(self.kbytes(z, "_kos_event_sleeping", 4), bytes(range(1, 5)))
        profile = Profile(z, 1).attach()
        profile.state.enabled = 1
        for tick in range(16):
            start = z.tstates
            z.assert_int(4)
            z.step()
            result, _ = z.run(LIMIT, StopSet([self.sym("p_return")]), halt=True)
            self.assertEqual(result, "stop" if tick == 15 else "halt")
        profile.detach()
        self.assertEqual(self.states(z).count(3), count-1)
        self.assertEqual(self.running(z), 0)
        self.assertEqual(self.kbytes(z, "_kos_event_sleeping", 4), bytes(4))
        print("simultaneous fallbacks", count, "last IRQ to return T", z.tstates-start,
              "longest mask T", profile.state.mask_worst)
        self.assertLess(profile.state.mask_worst, 64000)

    def test_sdk_wait_requires_enabled_nonhandler(self):
        for op in (7, 8, 9):
            for nested in (False, True):
                z = self.boot()
                self.subscribe_waiter(z, 0)
                if nested:
                    self.arm_event(z, 0)
                    self.call(z, 0x27, stops=("p_event",))
                self.put(z, ARGS, bytes(5) + bytes([op]))
                z.pc, z.a, z.hl = self.sym("p_call"), WAIT, ARGS
                z.iff1 = z.iff2 = nested
                self.run_to(z, ("p_return",))
                self.assertEqual((z.f & 1, z.a), (1, EBUSY))
                self.assertEqual(self.states(z)[0], 1)

    def wait_route(self, z, pid, endpoint, device, standard=True):
        tag = 32 + pid
        row = self.channel(z, pid, pid, tag, endpoint, 0)
        z.phys[kphys(self.sym("_ipc_ep_meta")) + 7 * endpoint] = device
        if standard:
            z.phys[self.slot(z, pid) + 82] = tag
        return row, tag

    def test_readiness_before_arm_and_per_route_fifo(self):
        # With two active causes, an inherited reader may claim either
        # lane. A direct second keyboard leaves serial for its oldest reader.
        for direct in (True, False):
            z = self.boot()
            hint = kphys(self.sym("_process_test_hints"))
            self.wait_route(z, 0, 2, 4)
            z.phys[hint] = 4
            self.ok(z, WAIT, bytes(5)+b"\7")
            self.assertEqual(self.kbytes(z, "_process_input", 1), b"\0")
            z.phys[hint] = 0
            for _ in range(3):
                self.start_job(z)
            _, tag = self.wait_route(z, 1, 2, 4, standard=not direct)
            self.wait_route(z, 2, 3, 1)
            both = 76 if direct else 72
            for pid, routes in ((0, 72), (1, both), (2, both | 2)):
                self.assertEqual(self.running(z), pid)
                channel = tag if pid == 1 and direct else 0
                self.call(z, WAIT, bytes([channel])+bytes(4)+b"\7", stops=("p_idle",))
                self.assertEqual(self.kbytes(z, "_process_input", 1), bytes([routes]))
            z.phys[hint] = 6
            self.assertEqual(self.tick(z), 3)
            expected = [3, 4, 3, 1] if direct else [3, 3, 4, 1]
            self.assertEqual(self.states(z)[:4], bytes(expected))
            self.assertEqual(self.kbytes(z, "_process_input", 1), bytes([68 if direct else 2]))
            self.assertEqual(self.tick(z), 3)
            self.assertEqual(self.states(z)[:4], bytes([3, 3, 3, 1]))
            self.assertEqual(self.kbytes(z, "_process_input", 1), b"\0")
            self.assertEqual(self.tick(z), 0)

    def test_software_post_never_acknowledges_hardware(self):
        z = self.boot()
        self.arm_event(z, 0)
        z.pc, z.a, z.hl = self.sym("p_call"), 0x27, ARGS
        for _ in range(6000):
            if z.pc == self.sym("p_event"):
                break
            self.assertNotEqual(z.rd16(z.pc), 0x4ded)
            z.step()
        self.assertEqual(z.pc, self.sym("p_event"))
        self.event_return(z, ("p_return",))
        self.assertEqual((z.f & 1, z.a), (1, ENOSYS))

    def test_pending_owner_at_wait_boundary(self):
        for op in (2, 3, 7, 8, 9):
            with self.subTest(op=op):
                z = self.boot()
                if op in (7, 8, 9):
                    self.subscribe_waiter(z, 0)
                if op == 8:
                    self.mouse_row(z, 0)
                self.post_at_wait(z, bytes(5) + bytes([op]), 0, 1)
                self.run_to(z, ("p_event", "p_return"), limit=50000)
                self.assertEqual(z.pc, self.sym("p_event"))
                self.assertEqual((z.hl, z.de), (1, 0))
                self.assertEqual(self.kbytes(z, "_process_input", 1), bytes(1))
                self.assertEqual(self.field(z, 0, 148, 4), bytes(4))
                self.event_return(z, ("p_return",))
                self.assertEqual((z.hl, z.f & 1), (0, 0))

    def test_delivery_must_match_owner_and_wait_kind(self):
        for owner, context in ((0, 0), (1, 2)):
            z = self.boot()
            self.start_job(z)
            self.post_at_wait(z, bytes(5) + b"\2", owner, context)
            self.run_to(z, ("p_idle", "p_event"))
            self.assertEqual(self.running(z), 1)
            self.assertEqual(self.states(z)[0], 4)
        z = self.boot()
        token = self.start_job(z)
        self.post_at_wait(z, token + b"\0", 0, 1)
        self.run_to(z, ("p_idle", "p_event"))
        self.assertEqual(self.running(z), 1)
        self.assertEqual(self.states(z)[0], 4)
        self.call(z, EXIT, le16(0xa511), stops=("p_event", "p_return"))
        self.assertEqual(z.pc, self.sym("p_event"))
        self.event_return(z, ("p_return",))
        self.assertEqual(z.hl, 0xa511)

    def test_masked_and_nested_handlers_do_not_satisfy_signal(self):
        for active in (False, True):
            z = self.boot()
            self.start_job(z)
            if active:
                self.arm_event(z, 0)
                self.call(z, 0x27, stops=("p_event",))
            self.put(z, ARGS, bytes(5) + b"\2")
            z.pc, z.a, z.hl = self.sym("p_call"), WAIT, ARGS
            z.iff1 = z.iff2 = active
            self.run_to(z, ("kos_gate_exit_tail",))
            self.arm_event(z, 0)
            self.run_to(z, ("p_idle", "p_event"))
            self.assertEqual(self.running(z), 1)
            self.assertEqual(self.states(z)[0], 4)
            self.assertEqual(self.kword(z, "_kos_event_table", 2), 1)
            self.assertEqual(self.field(z, 0, 20, 1), bytes([1 if active else 2]))

    def test_acknowledged_input_probe_delivers_timer_event(self):
        z = self.boot()
        self.start_job(z)
        self.call(z, WAIT, bytes(5) + b"\3", stops=("p_idle",))
        self.assertEqual(self.running(z), 1)
        self.arm_event(z, 1)
        z.assert_int(4)
        acknowledgements = 0
        for _ in range(12000):
            if z.pc == self.sym("p_event"):
                break
            if z.rd(z.pc) == 0xed and z.rd(z.pc+1) == 0x4d:
                acknowledgements += 1
            z.step()
        self.assertEqual(z.pc, self.sym("p_event"))
        self.assertEqual(acknowledgements, 1)
        self.assertEqual((z.hl, z.de), (1, 0))
        self.event_return(z, ("p_idle",))
        self.assertEqual(self.states(z)[0], 4)

    def test_exclusive_hold_admit_and_discard(self):
        for admit in (False, True):
            z = self.boot()
            old = self.owners(z)
            leader = self.start_job(z, 4)
            self.assertEqual(self.running(z), 1)
            held = self.start_job(z)
            self.assertEqual(self.states(z)[2], 6)
            self.fails(z, WAIT, held + b"\1", 0x19)
            self.assertEqual(self.turn(z), 1)
            if admit:
                self.call(z, WAIT, held + b"\0", stops=("p_idle",))
                self.assertEqual(self.running(z), 2)
                self.exit(z, 42)
                self.assertEqual((self.running(z), z.hl), (1, 42))
            self.exit(z, 18)
            self.assertEqual(self.running(z), 0)
            self.assertEqual(self.states(z)[2], 0)
            self.assertEqual(self.owners(z), old)
            self.assertEqual(self.ok(z, WAIT, leader + b"\0"), 18)

    def test_exclusive_parks_unrelated_input_and_keeps_notifications(self):
        for notify in (False, True):
            z = self.boot()
            sleeper = self.start_job(z)
            self.assertEqual(self.turn(z), 1)
            self.call(z, WAIT, bytes(5) + b"\3")
            self.assertEqual((self.running(z), self.states(z)[1]), (0, 4))
            leader = self.start_job(z, 4)
            self.assertEqual(leader[0], 2)
            self.assertEqual(self.kbytes(z, "_process_input", 1), bytes(1))
            for _ in range(18):
                self.assertEqual(self.tick(z), 2)
            self.assertEqual(self.states(z)[1], 4)
            if notify:
                self.ok(z, WAIT, sleeper + b"\5")
                self.assertEqual(self.states(z)[1], 3)
            # Only this domain's own input may arm timer probes. Exactly
            # sixteen empty ticks resume the leader, never the parked child.
            self.put(z, ARGS, bytes(5) + b"\3")
            z.pc, z.a, z.hl = self.sym("p_call"), WAIT, ARGS
            self.assertEqual(z.run(LIMIT, halt=True)[0], "halt")
            self.assertEqual(self.kbytes(z, "_process_input", 1), b"\1")
            for n in range(16):
                z.assert_int(4)
                z.step()
                result, _ = z.run(LIMIT, StopSet([self.sym("p_return")]), halt=True)
                self.assertEqual(result, "stop" if n == 15 else "halt", n)
            self.assertEqual(self.running(z), 2)
            self.exit(z, 0)
            self.assertEqual(self.running(z), 0)
            self.assertEqual(self.kbytes(z, "_process_input", 1), bytes([not notify]))
            if not notify:
                self.ok(z, WAIT, sleeper + b"\5")
            self.assertEqual(self.turn(z), 1)
            self.exit(z, 0)
            self.assertEqual(self.ok(z, WAIT, sleeper + b"\0"), 0)
            self.assertEqual(self.ok(z, WAIT, leader + b"\0"), 0)

    def test_gate_tick_debt_and_masked_wait(self):
        z = self.boot()
        token = self.start_job(z)
        self.assertEqual([self.tick(z) for _ in range(2)], [0, 0])
        self.call(z, WAIT, bytes(5) + b"\4", stops=("_kernel_syscall_dispatch",))
        original = z.sp
        z.iff1 = z.iff2 = True
        z.ei_delay = 0
        z.assert_int(4)
        z.step()
        self.run_to(z, ("_kernel_syscall_dispatch",))
        self.assertEqual((z.sp, self.running(z), z.mapper.dat_bank), (original, 0, 0))
        self.assertEqual(self.kbytes(z, "_process_due", 1), b"\1")
        self.run_to(z, ("p_idle",))
        self.assertEqual(self.running(z), 1)
        self.assertEqual(self.turn(z), 0)
        # A voluntary wait can detach with interrupts disabled. Executing
        # an unrelated process must not enable the waiting caller on return.
        self.put(z, ARGS, token + b"\0")
        z.pc, z.a, z.hl = self.sym("p_call"), WAIT, ARGS
        z.iff1 = z.iff2 = False
        self.run_to(z, ("p_return",))
        self.assertEqual(self.running(z), 1)
        self.exit(z, 63)
        self.assertEqual((self.running(z), z.hl, z.iff1), (0, 63, False))

    def test_foreground_and_redirected_custody(self):
        def launch(z, flags, output=0, stdin=0):
            return le16(0x600) + le16(1) + bytes(4) + bytes([flags, output, stdin, 0, 0])

        z = Z80(self.rom, b"")
        self.run_to(z, ("_process_test_main",))
        z.wr(self.sym("_process_test_publish"), 1)
        self.run_to(z, ("p_idle",))
        table = self.slot(z, 0) + 156
        std = self.field(z, 0, 81, 2)
        self.assertTrue(all(std))
        def row(tag):
            return table + 4 * (tag & 31)
        def owners():
            return tuple(z.phys[row(tag)+1] for tag in std)
        self.ok(z, START, launch(z, 8))
        self.assertEqual(owners(), (65, 65))
        self.fails(z, START, launch(z, 8), EBUSY)
        self.assertEqual(self.turn(z), 1)
        self.exit(z, 0)
        self.assertEqual(owners(), (0, 0))
        harness = TestProcessOwnership()
        harness.syms = self.syms
        def bind(ep, obj):
            harness.enter_gate(z)
            result = harness.invoke(z, "_vfs_channel_bind", 0, ep, extra=bytes([obj, 0]))
            harness.leave_gate(z)
            self.assertTrue(32 <= result < 256)
            return result
        def close(tag):
            harness.enter_gate(z)
            self.assertEqual(harness.invoke(z, "_vfs_channel_release",
                                           hl=0xa09c + (tag & 31)*4, extra=bytes(1)), 0)
            harness.leave_gate(z)
        tag = bind(*z.phys[row(std[0])+2:row(std[0])+4])
        self.fails(z, START, launch(z, 16, tag), EBUSY)
        close(tag)
        at = self.kbytes(z, "_ipc_refs_page", 1)[0]*PAGE + 512*9 + 2*17
        def count(n):
            self.assertEqual(bytes(z.phys[at:at+2]), le16(n))
        count(0)
        tag = bind(9, 17)
        count(1)
        self.fails(z, START, launch(z, 16, 0, tag), EINVAL)
        self.fails(z, START, launch(z, 16, tag, 255), EBUSY)
        self.assertEqual(z.phys[row(tag)+1], 0)
        count(1)
        self.ok(z, START, launch(z, 16, tag))
        self.assertEqual(owners(), (0, 0))
        borrower = self.turn(z)
        self.assertEqual(z.phys[row(tag)+1], 64 + borrower)
        self.assertEqual(self.field(z, borrower, 82, 1), bytes(1))
        count(2)
        self.exit(z, 0)
        self.assertEqual(z.phys[row(tag)+1], 0)
        count(1)
        close(tag)
        count(0)

    def test_weighted_round_robin(self):
        z = self.boot()
        for flags in (1, 2, 2):
            self.start_job(z, flags)
        selected = [self.turn(z) for _ in range(12)]
        self.assertEqual(selected, [1, 2, 0, 1, 3, 0] * 2)

    def test_preempted_registers_open_view_and_active_handler(self):
        z = self.zoned()
        h = self.alloc(z, PAGE)
        v, _, _ = self.prepare(z, h, 0, 1, PAGE)
        self.shows(z, OPEN, v, (9,))
        self.start_job(z)
        self.arm_event(z, 0)
        self.take_irq(z)
        self.run_to(z, ("p_event",))
        self.assertEqual(self.kbytes(z, "_kos_event_in_handler", 1), b"\1")
        z.pc = self.sym("p_idle")
        self.set_regs(z, 97)
        z.a, z.f, z.hl = 0xb7, 0x43, 0xae44
        names = REGS + ("a", "f", "hl", "sp", "pc")
        before = tuple(getattr(z, name) for name in names)
        mapping = hardware(z)[8:]
        self.assertEqual([self.tick(z) for _ in range(3)], [0, 0, 1])
        self.assertEqual(self.kbytes(z, "_kos_event_in_handler", 1), b"\0")
        self.assertEqual([self.tick(z) for _ in range(3)], [1, 1, 0])
        self.assertEqual(tuple(getattr(z, name) for name in names), before)
        self.assertEqual(hardware(z)[8:], mapping)
        self.assertEqual(self.kbytes(z, "_kos_event_in_handler", 1), b"\1")
        self.event_return(z, ("p_idle",))


class TestProcessOwnership(ViewCase):
    """Use one launched fixture application, even with all 32 allocated slots."""

    def enter_gate(self, z, enabled=False):
        z.pc, z.a, z.hl = self.sym("p_call"), 0x27, ARGS
        z.iff1 = z.iff2 = enabled
        self.run_to(z, ("_kernel_syscall_dispatch",))
        self.assertEqual(z.mapper.dat_bank, 0)
        self.saved = z.sp, z.pc, z.ix, z.iy

    def invoke(self, z, name, a=0, hl=0, de=0, extra=b""):
        """Call a private SDCC entry with the real gate's page-zero loan."""
        z.sp = self.saved[0] - 8 - len(extra)
        for i, byte in enumerate(extra):
            z.wr(z.sp + i, byte)
        z.push16(0x5EF0)
        z.pc, z.a, z.hl, z.de = self.sym(name), a, hl, de
        self.assertEqual(z.run(LIMIT, stops=StopSet([0x5EF0]))[0], "stop", name)
        self.assertGreaterEqual(z.sp, self.sym("kos_gate_stack"))
        return z.de

    def leave_gate(self, z, stop="p_return"):
        z.sp, z.pc, z.ix, z.iy = self.saved
        self.run_to(z, (stop,))

    def test_direct_reference_word_at_full_provisioned_capacity(self):
        # Provision every scheduler identity without inventing 32 physical
        # program images. Drive the actual 512 bind and release operations.
        z = self.boot()
        self.enter_gate(z)
        counter = self.kbytes(z, "_ipc_refs_page", 1)[0] * PAGE + PAGE - 2
        def check(n):
            self.assertEqual(bytes(z.phys[counter:counter+2]), le16(n | (0x8000 if n else 0)))
        def bind(pid, flags=0):
            return self.invoke(z, "_vfs_channel_bind", pid, 15, extra=bytes([255, flags]))
        check(0)
        for pid in range(32):
            if pid:
                self.assertEqual(self.invoke(z, "_process_slot_alloc"), pid)
            for i in range(16):
                self.assertEqual(bind(pid, 128 if pid == i == 0 else 0), i + 32)
                check(pid*16 + i + 1)
        def all_rows():
            return tuple((self.field(z, pid, 156, 64), self.field(z, pid, 255, 1))
                         for pid in range(32))
        full = all_rows()
        self.assertEqual(bind(31), 0xffe9)
        self.assertEqual(all_rows(), full)
        check(512)
        for n in reversed(range(512)):
            pid, i = divmod(n, 16)
            self.assertEqual(self.invoke(z, "_vfs_channel_release",
                                         hl=0xa09c + 256*pid + 4*i, extra=bytes(1)), 0)
            check(n)
        self.assertTrue(all(rows[1::4] == bytes([255])*16 for rows, _ in all_rows()))
        self.leave_gate(z)

    def test_private_channel_saturation_and_release_identity(self):
        z = self.boot()
        self.enter_gate(z)
        self.assertEqual(self.invoke(z, "_process_slot_alloc"), 1)
        refs = self.kbytes(z, "_ipc_refs_page", 1)[0] * PAGE
        original = hardware(z), mirror(z)
        def counted(ep):
            at = refs + 512 * ep + 510
            return int.from_bytes(z.phys[at:at+2], "little")
        def bind(pid, ep=1, exclusive=0):
            result = self.invoke(z, "_vfs_channel_bind", pid, ep, extra=bytes([255, exclusive]))
            self.assertEqual((hardware(z), mirror(z)), original)
            return result
        def close(pid, tag, expected):
            z.sp = self.saved[0] - 9
            z.wr(z.sp, 0)
            z.push16(0x5ef0)
            z.pc = self.sym("_vfs_channel_release")
            z.hl = 0xa09c + 256 * pid + (tag & 31) * 4
            call = self.sym("_kos_ipc_call")
            while True:
                self.assertEqual(z.run(LIMIT, stops=StopSet([call, 0x5ef0]),
                                       check_first=False)[0], "stop")
                if z.pc != call:
                    break
                self.assertIsNotNone(expected)
                self.assertEqual((z.a, z.rd16(z.de), z.rd16(z.de + 2)), (1, 0xffff, expected))
                expected = None
            self.assertIsNone(expected)
            self.assertEqual(z.de, 0)
            self.assertEqual((hardware(z), mirror(z)), original)
        # The exclusive claim carries a release duty even while an ordinary
        # user remains. The ordinary release duty belongs to the last row.
        first = bind(0, exclusive=128)
        self.assertEqual(first, 32)
        self.assertEqual(counted(1), 0x8001)
        tail = [bind(0, 15) for _ in range(15)]
        self.assertEqual(tail, list(range(33, 48)))
        self.assertEqual(bind(0), 0xffe9)
        self.assertEqual(counted(15), 15)
        self.assertEqual(bind(1), first)
        second = bind(1)
        self.assertEqual(counted(1), 0x8003)
        close(0, first, 1)
        self.assertEqual(counted(1), 2)
        close(1, first, None)
        self.assertEqual(counted(1), 1)
        close(1, second, 0)
        self.assertEqual(counted(1), 0)
        for tag in tail:
            close(0, tag, None)
        self.assertEqual(counted(15), 0)
        self.assertEqual(bind(0), first + 32)
        close(0, first + 32, 0)
        self.leave_gate(z)

    def test_mouse_unbind_invalidates_the_selected_generation(self):
        z = self.boot()
        row, tag = TestScheduling.mouse_row(self, z, 0, 0)
        z.phys[kphys(self.sym("_process_test_hints"))] = 128
        self.ok(z, WAIT, bytes(5) + b"\x08")
        self.assertEqual(self.kbytes(z, "_input_mouse_tag", 1), bytes([tag]))
        # A different live row still names this endpoint, so an endpoint
        # RELEASE callback alone could not enforce this retirement.
        TestScheduling.mouse_row(self, z, 0, 1)
        self.enter_gate(z)
        self.assertEqual(self.invoke(z, "_vfs_channel_release",
                                     hl=0xA09C, extra=b"\0"), 0)
        self.assertEqual(z.phys[row+1], 255)
        self.assertEqual(self.kbytes(z, "_input_mouse_tag", 1), b"\0")
        replacement = self.invoke(z, "_vfs_channel_bind", 0, 11, extra=bytes(2))
        self.assertEqual(replacement, tag + 32)
        self.leave_gate(z)
        self.assertEqual(self.kbytes(z, "_input_mouse_owner", 1), b"\0")
        self.assertEqual(self.kbytes(z, "_process_test_visits", 1), b"\2")
        self.fails(z, WAIT, bytes(5) + b"\x08", EINVAL)

    def test_direct_keyboard_identity_and_reuse(self):
        z = self.boot()
        row, tag = TestScheduling.wait_route(self, z, 0, 2, 4, standard=False)
        request = bytes([tag, 0, 0, 0, 0, 7])
        # Invalid before arm, including a fresh generation in the same row.
        for owner, replacement in ((255, tag), (0, tag+32), (1, tag)):
            z.phys[row:row+2] = bytes([replacement, owner])
            self.fails(z, WAIT, request, EINVAL)
            self.assertEqual(self.kbytes(z, "_process_input", 1), b"\0")
        z.phys[row:row+2] = bytes([tag, 0])
        TestScheduling.start_job(self, z)
        self.call(z, WAIT, request, stops=("p_idle",))
        self.assertEqual(self.kbytes(z, "_process_input", 1), bytes([68]))
        # Only the owner can release the tag. By its next instruction the
        # matching sleeper is already unlinked. Reusing the slot for serial
        # cannot leave any subscription to that slot or its new endpoint.
        z.phys[kphys(self.sym("_process_test_hints"))] = 4
        self.assertEqual(TestScheduling.tick(self, z), 1)
        self.assertEqual(self.states(z)[0], 3)
        self.assertEqual(self.kbytes(z, "_process_input", 1), b"\0")
        self.assertEqual(TestScheduling.turn(self, z), 0)
        self.enter_gate(z)
        table = 0xA09C
        self.assertEqual(self.invoke(z, "_vfs_channel_release", hl=table, extra=b"\0"), 0)
        self.assertEqual(z.phys[row+1], 255)
        z.phys[kphys(self.sym("_ipc_ep_meta")) + 21] = 1
        replacement = self.invoke(z, "_vfs_channel_bind", 0, 3, extra=bytes(2))
        self.assertEqual(replacement, tag+32)
        self.leave_gate(z)
        self.fails(z, WAIT, request, EINVAL)
        self.fails(z, WAIT, bytes([tag+32]) + request[1:], EINVAL)
        self.assertEqual(self.kbytes(z, "_process_input", 1), b"\0")

    def test_all_slots_share_real_policy_queues(self):
        # Exercise the serialized selector without allocating 224 pages.
        z = self.boot()
        self.enter_gate(z)
        z.wr(self.sym("_process_start_flags"), 1)
        for pid in range(1, 32):
            self.assertEqual(self.invoke(z, "_process_slot_alloc"), pid)
            self.assertEqual(self.field(z, pid, 156, 64), b"".join(
                bytes((i, 255, 0, 0)) for i in range(16)))
            self.assertEqual(self.field(z, pid, 220, 36), bytes(36))
            self.put(z, ARGS, bytes([pid, 0]) + le16(0x100) + le16(0xdfff))
            self.assertEqual(self.invoke(z, "_kos_process_service", 0xfc, de=ARGS), 0)
        self.assertEqual(self.invoke(z, "_process_slot_alloc"), 0xfffa)
        for pid in list(range(1, 32)) + list(range(32)) + [0]:
            self.assertEqual(self.invoke(z, "_kos_process_service", 0xfa), pid)
            z.wr(self.sym("_process_running_pid"), pid)
            self.assertEqual(self.states(z).count(1), 1)
            self.assertEqual(self.states(z).count(3), 31)

    def test_all_real_namespace_rows(self):
        z = self.boot()
        self.enter_gate(z)
        text, out, std, block = 0x1800, 0x1900, 0x1A00, 0x1B00
        def call(*args, **kwargs):
            return self.invoke(z, *args, **kwargs)

        def select(pid):
            z.wr(self.sym("_process_running_pid"), pid)

        def start(pid, parent, origin, expected=0):
            self.put(z, text, origin + b"\0")
            self.put(z, std, b"\xAA\xBB")
            self.assertEqual(call("_vfs_process_start", pid, parent,
                                  extra=le16(std) + le16(text if origin else 0)), expected)
            return self.get(z, std, 2)

        def cwd(pid):
            ptr = call("_vfs_cwd_for", pid)
            return bytes(z.rd(ptr + i) for i in range(128)).split(b"\0")[0]

        def change(pid, path):
            select(pid)
            self.put(z, text, path + b"\0")
            base = call("_vfs_cwd_for", pid)
            self.assertEqual(call("_vfs_path_normalize_at", hl=base, de=text,
                                  extra=le16(out) + le16(128)), 0)
            self.assertEqual(call("_vfs_cwd_store", hl=out), 0)

        def query(pid, origin):
            select(pid)
            self.put(z, block, le16(out) + le16(128))
            self.put(z, out, b"?" * 128)
            self.assertEqual(call("_kos_service_invoke", 0x15, de=block),
                             len(origin) if origin else 0xFFFB)
            result = origin + b"\0" if origin else b"?" * 128
            self.assertEqual(self.get(z, out, len(result)), result)

        paths, origins, standards = [], [], []
        z.wr(self.sym("_process_test_publish"), 1)
        for pid in range(32):
            if pid:
                self.assertEqual(call("_process_slot_alloc"), pid)
            if pid == 7:
                z.wr(self.sym("_process_start_flags"), 0)
            parent = pid - 1 if pid >= 2 else 255
            origin = ("/fs/P%d.EXE" % pid).encode()
            origins.append(origin)
            standards.append(start(pid, parent, origin))
            if 0 < pid < 7:
                self.assertTrue(all(standards[-1]))
            elif pid >= 7:
                self.assertEqual(standards[-1], bytes(2))
            self.assertEqual(cwd(pid), paths[-1] if pid >= 2 else b"/")
            change(pid, ("/fs/./D%d/../D%d" % (pid, pid)).encode())
            paths.append(("/fs/D%d" % pid).encode())
        self.assertEqual(call("_process_slot_alloc"), 0xFFFA)
        for invalid in (32, 255):
            self.assertEqual(start(invalid, 0, b"/bad", 0xFFFE), b"\xAA\xBB")
            self.assertEqual(cwd(invalid), b"/")
            query(invalid, b"")
            call("_process_slot_release", invalid)
        for pid in range(32):
            self.assertEqual(cwd(pid), paths[pid])
            query(pid, origins[pid])
        change(6, b"../LAST")
        paths[6] = b"/fs/LAST"
        self.assertEqual(start(6, 0, b""), standards[6])
        query(6, b"")
        origins[6] = b"/" + b"x" * 126
        self.assertEqual(start(6, 0, origins[6]), standards[6])
        z.wr(self.sym("_process_test_cwd_fail"), 1)
        self.assertEqual(start(6, 0, b"/wrong", 0xFFFA), b"\xAA\xBB")
        z.wr(self.sym("_process_test_cwd_fail"), 0)
        self.assertEqual(cwd(6), paths[6])
        query(6, origins[6])
        select(0)
        call("_process_slot_release", 3)
        self.assertEqual(cwd(3), b"/")
        query(3, b"")
        self.assertEqual(call("_process_slot_alloc"), 3)
        self.assertEqual(start(3, 0, b""), bytes(2))
        paths[3], origins[3] = paths[0], b""
        for pid in range(32):
            self.assertEqual(cwd(pid), paths[pid])
            query(pid, origins[pid])
        select(0)
        for pid in range(1, 32):
            call("_process_slot_release", pid)
        self.assertEqual(z.rd(self.sym("_process_test_cwd_live")), 1)
        self.leave_gate(z)

    def notify(self, z, pid, handler):
        self.channel(z, pid, 0, 32, 2, 0)
        z.phys[kphys(self.sym("_ipc_ep")) + 16] = 1
        return bytes([32, 0]) + le16(handler) + le16(self.sym("p_event"))

    def test_zero_and_last_subscribers(self):
        for pid in (0, 31):
            z = self.boot()
            if pid:
                self.enter_gate(z)
                for slot in range(1, 31):
                    self.assertEqual(self.invoke(z, "_process_slot_alloc"), slot)
                self.leave_gate(z)
                self.exec_child(z)
            self.assertEqual(self.running(z), pid)
            self.fails(z, 0x0D, self.notify(z, pid, 0), 5)
            self.ok(z, 0x0D, self.notify(z, pid, 0x1400))
            self.ok(z, 0x0D, self.notify(z, pid, 0x1500))
            row = self.sym("_kos_event_table")
            self.assertEqual(self.kbytes(z, "_kos_event_table", 1), bytes([pid + 1]))
            self.assertEqual(int.from_bytes(self.field(z, pid, 101, 2), "little"), 0x1500)
            self.enter_gate(z, enabled=True)
            for bank in (0, pid + 1):
                self.invoke(z, "_kos_event_post", hl=1, extra=bytes([bank]))
            self.assertEqual((z.rd16(row + 2), z.rd16(row + 4)), (1, 1))
            self.leave_gate(z, "p_event")
            before = self.bank(z)
            if not pid:
                self.exec_child(z)
                self.exit(z, 0xFE01)
                self.assertEqual((z.f & 1, z.hl), (0, 0xFE01))
                self.assertEqual(self.bank(z), before)
            self.event_return(z, ("p_return",))
            self.ok(z, 0x0D, self.notify(z, pid, 0))
            self.assertEqual(self.kbytes(z, "_kos_event_table", 1), bytes(1))
            self.fails(z, 0x0D, self.notify(z, pid, 0), 5)
            if pid:
                self.ok(z, 0x0D, self.notify(z, pid, 0x1400))
                self.exit(z, 0xFEDC)
                self.assertEqual((self.running(z), z.hl), (0, 0xFEDC))
                self.assertEqual(self.kbytes(z, "_kos_event_table", 1), bytes(1))
                self.exec_child(z)
                self.fails(z, 0x0D, self.notify(z, pid, 0), 5)

    def test_return_save_refusal_unwinds_inherited_channels_and_namespace(self):
        z = Z80(self.rom, b"")
        self.run_to(z, ("_process_test_main",))
        z.wr(self.sym("_process_test_publish"), 1)
        self.run_to(z, ("p_idle",))

        def live():
            channels = b"".join(self.field(z, p, 156, 64) for p in range(32))
            return tuple(channels[i:i + 4] for i in range(0, len(channels), 4)
                         if channels[i + 1] != 255)

        before = live(), self.owners(z), self.bank(z)
        self.assertEqual(len(live()), 2)
        self.call(z, EXEC, le16(0x0600) + le16(1) + bytes(4),
                  stops=("_kos_service_invoke",))
        self.assertEqual(z.a, 0xFB)
        self.run_to(z, ("_kos_service_invoke",))
        self.assertEqual(z.a, 0xFC)
        self.assertEqual(len(live()), 4)
        self.assertEqual(z.rd(self.sym("_process_test_cwd_live")), 3)
        # Inject admission failure at the actual save edge after allocation.
        z.de, z.pc, z.sp = 0xFFFA, z.rd16(z.sp), z.sp + 2
        self.run_to(z, ("p_return",))
        self.assertEqual((z.f & 1, z.a, self.running(z)), (1, ENOSPC, 0))
        self.assertEqual((live(), self.owners(z), self.bank(z)), before)
        self.assertEqual(self.kbytes(z, "_process_test_cwd_live", 1), b"\x01")
        self.exec_child(z)
        self.assertEqual((self.running(z), len(live())), (1, 4))
        self.exit(z, 0xFEDC)
        self.assertEqual((z.hl, live(), self.owners(z)), (0xFEDC, *before[:2]))

    def test_masked_exec_returns_masked(self):
        z = self.boot()
        self.put(z, ARGS, le16(0x0600) + le16(1) + bytes(4))
        z.a, z.hl, z.pc = EXEC, ARGS, self.sym("p_call")
        z.iff1 = z.iff2 = False
        self.run_to(z, ("p_idle",))
        self.assertEqual(self.running(z), 1)
        self.exit(z, 0xFFFF)
        self.assertEqual((self.running(z), z.hl, z.a, z.f & 1), (0, 0xFFFF, 0, 0))
        self.assertFalse(z.iff1 or z.iff2)


class TestMappingRules(ViewCase):
    """The NMI rule (architecture 2.7.6) on the page paths - exec, exit,
    the copy windows, a zone's view: the mirrors are written before each
    mapper OUT, and RT ticks across them change nothing."""

    def trace(self, z, start, done):
        start(z)
        trace = [(hardware(z), mirror(z))]
        while not done(z):
            z.step()
            trace.append((hardware(z), mirror(z)))
            self.assertLess(len(trace), 400000)
        return trace

    def assert_ordering(self, name, trace):
        changes = [i for i in range(1, len(trace))
                   if trace[i][0] != trace[i - 1][0]]
        self.assertTrue(changes, "%s changes no mapping" % name)
        nxt = iter(changes + [None])
        upcoming = next(nxt)
        for b, (hw, mir) in enumerate(trace):
            while upcoming is not None and upcoming <= b:
                upcoming = next(nxt)
            diff = [r for r in range(17) if hw[r] != mir[r]]
            if upcoming is None:
                self.assertEqual(diff, [], "%s: boundary %d" % (name, b))
                continue
            new = trace[upcoming][0]
            for r in diff:
                self.assertEqual(mir[r], new[r],
                                 "%s: boundary %d register %d"
                                 % (name, b, r))

    def start_call(self, number, block, stop):
        def start(z):
            self.put(z, ARGS, block)
            z.a = number
            z.h, z.l = ARGS >> 8, ARGS & 0xFF
            z.pc = self.sym("p_call")
            z.iff1 = z.iff2 = True
        target = self.sym(stop)
        return start, lambda z: z.pc == target

    def test_every_page_path_orders_mirror_before_out(self):
        z = self.zoned()
        b = self.alloc(z, 0x4000)
        view = self.prepare(z, b, 0, 1, 0x4000)[0]
        exec_block = le16(0x0600) + le16(1) + le16(0) + le16(0)
        rst_done = self.sym("p_rst_done")

        def view_start(op):
            def start(z):
                z.h, z.l = op, view
                z.pc = self.sym("p_rst")
            return start

        sequences = (
            ("view open", view_start(OPEN), lambda z: z.pc == rst_done),
            ("read through both copy windows and the view", ) +
            self.start_call(READ, le16(b) + le16(0x1F00) + le16(0x2F00) +
                            le16(0x200) + HIGH, "p_return"),
            ("exec", ) + self.start_call(EXEC, exec_block, "p_idle"),
            ("exit", ) + self.start_call(EXIT, le16(7), "p_return"),
            ("view close", view_start(CLOSE), lambda z: z.pc == rst_done),
        )
        for name, start, done in sequences:
            with self.subTest(sequence=name):
                self.assert_ordering(name, self.trace(z, start, done))
        self.assert_program_context(z, 0)

    def test_an_unchanged_image_is_not_reloaded(self):
        z = self.boot()
        start, done = self.start_call(FREE, le16(0), "p_return")
        trace = self.trace(z, start, done)
        self.assertEqual({hw[8:16] for hw, _ in trace},
                         {tuple(self.image(z, 0))})
        self.assertEqual(cached(z), self.image_addr(0))

    def test_rt_ticks_change_nothing(self):
        z = self.boot()
        z.rt_hz = 20000
        owners = self.owners(z)
        state = self.state(z)
        for i in range(6):
            before = self.exec_child(z, b"tick", seed=i)
            self.plan(z, self.running(z))
            m = self.alloc(z, 0x4000)
            self.write(z, m, 0x1F80, 0x1F00, pattern(i, 0x100))
            view = self.prepare(z, m, 0, 1, 0x4000)[0]
            self.shows(z, OPEN, view, (9, 10))
            self.assertEqual(self.get(z, 0x3F80, 0x100), pattern(i, 0x100))
            self.shows(z, CLOSE, view, (9, 10))
            self.exit(z, i)
            self.assert_preserved(z, before)
            self.assertEqual(self.state(z), state)
            self.assertEqual(self.owners(z), owners)
        self.assertGreater(z.nmi_count, 20)
        self.assertEqual(self.kword(z, "t_rt_count"), z.nmi_count)

    def test_a_large_copy_is_exact_under_dense_rt_ticks(self):
        z = self.boot()
        z.rt_hz = 40000
        before = z.nmi_count
        a = self.alloc(z, 0x4000)
        data = pattern(9, 0x2000)
        self.write(z, a, 0x1000, 0x2000, data)
        self.assertEqual(self.read(z, a, 0x1000, 0x4000, 0x2000), data)
        self.assertGreater(z.nmi_count - before, 50)
        self.assertEqual(mirror(z), hardware(z))
        self.assertEqual(self.kword(z, "t_rt_count"), z.nmi_count)


class TestViews(ViewCase):
    """VIEW_PREPARE / VIEW_RELEASE and the vector's OPEN / CLOSE: the
    syscalls check once, the vector writes exactly the zone's entries."""

    def test_open_and_close_write_exactly_the_zone_entries(self):
        z = self.zoned()
        a = self.alloc(z, 0x8000)                       # four pages
        for page in range(4):
            self.write(z, a, page * PAGE + 0x100, 0x1000,
                       pattern(page, 0x100))
        own = hardware(z)
        view, address, span = self.prepare(z, a, 0x2100, 1, 0x5000)
        self.assertEqual((address, span), (0x2100, 0x3F00))
        self.assertEqual(hardware(z)[8:], own[8:])              # nothing mapped
        self.shows(z, OPEN, view, (9, 10))
        self.assertEqual(hardware(z)[9:11], tuple(self.record(z, view)[6:8]))
        self.assertEqual(self.get(z, 0x2100, 0x100), pattern(1, 0x100))
        self.assertEqual(self.get(z, 0x4100, 0x100), pattern(2, 0x100))
        self.assertEqual(cached(z) >> 8, 0)
        self.shows(z, CLOSE, view, (9, 10))
        self.assertEqual(hardware(z)[8:], own[8:])
        self.assertEqual(cached(z), self.image_addr(0))

    def test_views_stack_per_zone_and_two_zones_show_together(self):
        z = self.zoned()
        own = hardware(z)
        a = self.alloc(z, 0x8000)
        b = self.alloc(z, 0x4000)
        for page in range(4):
            self.write(z, a, page * PAGE, 0x1000, pattern(page, 0x40))
        self.write(z, b, PAGE, 0x1000, pattern(9, 0x40))
        v1 = self.prepare(z, a, 0, 1, 0x4000)[0]
        v2, _, span = self.prepare(z, b, PAGE, 1, 0x4000)
        self.assertEqual(span, PAGE)                    # the object ends
        v3 = self.prepare(z, a, 3 * PAGE, 2, 1)[0]
        self.shows(z, OPEN, v1, (9, 10))
        self.shows(z, OPEN, v3, (11,))
        self.assertEqual(self.get(z, 0x2000, 0x40), pattern(0, 0x40))
        self.assertEqual(self.get(z, 0x4000, 0x40), pattern(1, 0x40))
        self.assertEqual(self.get(z, 0x6000, 0x40), pattern(3, 0x40))
        self.shows(z, OPEN, v2, (9, 10))
        self.assertEqual(self.get(z, 0x2000, 0x40), pattern(9, 0x40))
        self.assertEqual(hardware(z)[10], own[10])      # past b's end
        self.refused(z, CLOSE, v1, EBUSY)               # out of order
        self.refused(z, OPEN, v1, EBUSY)                # already open
        self.shows(z, CLOSE, v3, (11,))                 # its own stack
        self.assertEqual(hardware(z)[11], own[11])
        self.shows(z, CLOSE, v2, (9, 10))
        self.assertEqual(self.get(z, 0x2000, 0x40), pattern(0, 0x40))
        self.assertEqual(cached(z) >> 8, 0)
        self.shows(z, CLOSE, v1, (9, 10))
        self.assertEqual(hardware(z)[8:], own[8:])
        self.assertEqual(cached(z), self.image_addr(0))
        self.refused(z, CLOSE, v1, EINVAL)              # not open

    def test_a_prepared_view_opens_and_closes_repeatedly(self):
        z = self.zoned()
        own = hardware(z)
        a = self.alloc(z, 0x2000)
        self.write(z, a, 0x80, 0x1000, pattern(5, 0x80))
        view = self.prepare(z, a, 0x80, 2, 0x80)[0]
        pool = self.pool(z)
        for _ in range(5):
            self.shows(z, OPEN, view, (11,))
            self.assertEqual(self.get(z, 0x6080, 0x80), pattern(5, 0x80))
            self.shows(z, CLOSE, view, (11,))
            self.assertEqual(hardware(z)[8:], own[8:])
        self.assertEqual(self.pool(z), pool)
        self.ok(z, RELEASE, bytes([view, 0]))
        self.refused(z, OPEN, view, EINVAL)

    def test_unaligned_offsets_and_spans(self):
        z = self.zoned()
        own = hardware(z)
        one = self.alloc(z, 0x2000)
        view, address, span = self.prepare(z, one, 0x1F00, 1, 0x400)
        self.assertEqual((address, span), (0x3F00, 0x100))
        self.shows(z, OPEN, view, (9, 10))
        self.assertEqual(hardware(z)[10], own[10])      # default backing
        self.shows(z, CLOSE, view, (9, 10))
        # A 96 KiB object past 64 KiB, at an unaligned offset.
        big = self.alloc(z, 12, UNITS)
        self.write_at(z, big, 0x10123, 0x1000, pattern(7, 0x40))
        self.write_at(z, big, 0x12000, 0x1000, pattern(8, 0x40))
        view, address, span = self.prepare(z, big, 0x10123, 1, 0xFFFF)
        self.assertEqual((address, span), (0x2123, 0x4000 - 0x123))
        self.shows(z, OPEN, view, (9, 10))
        self.assertEqual(self.get(z, 0x2123, 0x40), pattern(7, 0x40))
        self.assertEqual(self.get(z, 0x4000, 0x40), pattern(8, 0x40))
        self.shows(z, CLOSE, view, (9, 10))
        # The object's last byte: one byte of span.
        view, address, span = self.prepare(z, big, 12 * PAGE - 1, 2, 5)
        self.assertEqual((address, span), (0x7FFF, 1))

    def test_prepare_and_release_refuse_before_anything_changes(self):
        z = self.zoned()
        a = self.alloc(z, 0x8000)
        stale = self.alloc(z, 0x2000)
        self.ok(z, FREE, le16(stale))
        pool = self.pool(z)
        for handle, offset, zone, length in (
                (a, 0, 0, 1), (a, 0, 5, 1), (a, 0, 3, 1),   # zones
                (a, 0x8000, 1, 1), (a, 0x40000, 1, 1),        # offsets
                (a, 0, 1, 0), (stale, 0, 1, 1), (0, 0, 1, 1)):
            with self.subTest(handle=handle, offset=offset, zone=zone,
                              length=length):
                self.fails(z, PREPARE,
                           self.prepare_block(handle, offset, zone, length),
                           EINVAL)
                self.assertEqual(self.pool(z), pool)
        views = [self.prepare(z, a, 0, 1, 1)[0] for _ in range(VIEW_MAX)]
        self.assertEqual(len(set(views)), VIEW_MAX)
        pool = self.pool(z)
        self.fails(z, PREPARE, self.prepare_block(a, 0, 1, 1), ENOSPC)
        self.assertEqual(self.pool(z), pool)
        self.shows(z, OPEN, views[0], (9, 10))
        opened = self.pool(z)
        self.fails(z, RELEASE, bytes([views[0], 0]), EBUSY)
        self.fails(z, RELEASE, bytes([views[1], 1]), EINVAL)
        self.assertEqual(self.pool(z), opened)
        self.shows(z, CLOSE, views[0], (9, 10))
        for view in views:
            self.ok(z, RELEASE, bytes([view, 0]))
        self.fails(z, RELEASE, bytes([views[0], 0]), EINVAL)
        # A released record comes back with another generation.
        again = self.prepare(z, a, 0, 1, 1)[0]
        self.assertEqual(again >> 3, views[0] >> 3)
        self.assertNotEqual(again, views[0])
        self.refused(z, OPEN, views[0], EINVAL)
        # A child cannot use, release or prepare against the parent's.
        self.exec_child(z)
        self.refused(z, OPEN, again, EINVAL)
        self.fails(z, RELEASE, bytes([again, 0]), EINVAL)
        self.fails(z, PREPARE, self.prepare_block(a, 0, 1, 1), EINVAL)

class TestViewBoundaries(ViewCase):
    """Views across the paths that save, restore or edit a mapping
    (spec: syscalls, IRQs and events, exec, exit, rollback, free): the
    caller's exact map comes back, a body edits only the entries it
    names, and no record outlives its object or its process.  The RT
    clock ticks densely through every test."""

    def boot(self):
        z = super().boot()
        z.rt_hz = 40000
        return z

    def test_a_syscall_resolves_buffers_through_open_views(self):
        """XMEM_READ and XMEM_WRITE with the caller's buffer in an open
        view, across the zone's edges and on a zone's default backing:
        each byte is the one the program addresses."""
        z = self.zoned()
        a = self.alloc(z, 0x8000)
        b = self.alloc(z, 0x2000)
        c = self.alloc(z, 0x2000)
        src = pattern(11, 0x400)
        self.write(z, b, 0, 0x1000, src)
        own = self.get(z, 0x1000, 0x7000)          # pages 0 (part) to 3
        view = self.prepare(z, a, PAGE, 1, 0x4000)[0]
        self.shows(z, OPEN, view, (9, 10))
        shown = self.get(z, 0x2000, 0x4000)         # a's pages 1 and 2
        # In the zone, straddling page 0 and the zone, straddling the two
        # zones (zone 2 on its default backing), and on that backing.
        reads = ((0x3000, 0, 0x100), (0x1F80, 0x100, 0x100),
                 (0x5F80, 0x200, 0x100), (0x6100, 0x300, 0x100))
        for buffer, offset, length in reads:
            with self.subTest(buffer=buffer):
                self.assertEqual(self.read(z, b, offset, buffer, length),
                                 src[offset:offset + length])
        # The other direction: the bytes the program sees there.
        span = self.get(z, 0x5F00, 0x200)
        self.write(z, c, 0, 0x5F00, span)
        self.assertEqual(self.read(z, c, 0, 0x0800, 0x200), span)
        # A view above it: the caller's map is the top view.
        upper = self.prepare(z, c, 0, 1, 1)[0]
        self.shows(z, OPEN, upper, (9, 10))
        self.assertEqual(self.read(z, b, 0, 0x2000, 0x80), src[:0x80])
        self.shows(z, CLOSE, upper, (9, 10))
        self.assertEqual(self.read(z, c, 0, 0x0800, 0x80), src[:0x80])
        self.shows(z, CLOSE, view, (9, 10))
        self.assertEqual(cached(z), self.image_addr(0))
        # Where each byte went: a's pages, the program's own pages.
        expect = bytearray(shown)
        expect[0x1000:0x1100] = src[:0x100]
        expect[0x0000:0x0080] = src[0x180:0x200]
        expect[0x3F80:0x4000] = src[0x200:0x280]
        self.assertEqual(self.read(z, a, PAGE, 0x0800, 0x400),
                         bytes(expect[:0x400]))
        self.assertEqual(self.read(z, a, PAGE + 0x1000, 0x0800, 0x100),
                         bytes(expect[0x1000:0x1100]))
        self.assertEqual(self.read(z, a, 3 * PAGE - 0x80, 0x0800, 0x80),
                         bytes(expect[0x3F80:0x4000]))
        mine = bytearray(own)
        mine[0x0F80:0x1000] = src[0x100:0x180]      # 1F80h-1FFFh
        mine[0x5000:0x5080] = src[0x280:0x300]      # 6000h-607Fh
        mine[0x5100:0x5200] = src[0x300:0x400]      # 6100h-61FFh
        got = self.get(z, 0x1000, 0x7000)
        mine[0:0x0F80] = got[0:0x0F80]              # page 0: the blocks
        self.assertEqual(got, bytes(mine))

    def test_an_event_inside_views_gets_its_views_back(self):
        """An IRQ and then an event delivered while the interrupted code
        has a view open: the handler opens, stacks and closes its own
        views, cannot close the interrupted one, and leaves two open;
        EVENT_RETURN closes those, a second delivery through the same
        frame sees the interrupted views, and the interrupted code gets
        its exact bank, registers and views back."""
        z = self.boot()
        self.exec_child(z)
        pid = self.running(z)
        self.plan(z, pid)
        a = self.alloc(z, 0x4000)
        b = self.alloc(z, 0x4000)
        c = self.alloc(z, 0x2000)
        for handle, seed in ((a, 1), (b, 2), (c, 3)):
            self.write(z, handle, 0, 0x1000, pattern(seed, 0x40))
        ours = self.prepare(z, a, 0, 1, 1)[0]
        stacked = self.prepare(z, b, 0, 1, 1)[0]
        other = self.prepare(z, c, 0, 2, 1)[0]
        left = self.prepare(z, b, 0, 2, 1)[0]
        self.shows(z, OPEN, ours, (9, 10))
        # An IRQ with nothing to deliver.
        bank, tops = self.bank(z), self.tops(z, pid)
        self.set_regs(z, 7)
        self.take_irq(z)
        self.run_to(z, ("p_idle",))
        self.assertEqual((self.bank(z), self.tops(z, pid)), (bank, tops))
        # The event.
        self.arm_event(z, pid)
        self.set_regs(z, 8)
        regs = {name: getattr(z, name) for name in REGS + ("sp",)}
        self.take_irq(z)
        self.run_to(z, ("p_event",))
        frame = z.sp
        self.assertEqual(self.get(z, 0x2000, 0x40), pattern(1, 0x40))
        self.shows(z, OPEN, stacked, (9, 10))
        self.shows(z, OPEN, other, (11,))
        self.refused(z, CLOSE, ours, EINVAL)        # not the handler's
        self.refused(z, OPEN, ours, EBUSY)
        self.shows(z, CLOSE, other, (11,))
        self.shows(z, OPEN, left, (11,))
        self.assertEqual(self.get(z, 0x2000, 0x40), pattern(2, 0x40))
        self.assertEqual(self.get(z, 0x6000, 0x40), pattern(2, 0x40))
        flags = self.live(z, pid)
        self.assertEqual({flags[v >> 3] & 0xC0 for v in (stacked, left)},
                         {0xC0})
        self.assertEqual(flags[ours >> 3] & 0xC0, 0x80)
        self.assertEqual(z.sp, frame)
        # A second event is pending: the return delivers it through the
        # same frame, with the handler's views closed.
        self.arm_event(z, pid)
        self.assertEqual(self.event_return(z, ("p_event", "p_idle")),
                         self.sym("p_event"))
        self.assertEqual(z.sp, frame)
        self.assertEqual(self.bank(z), bank)
        self.assertEqual(self.get(z, 0x2000, 0x40), pattern(1, 0x40))
        self.shows(z, OPEN, left, (11,))
        self.assertEqual(self.event_return(z, ("p_event", "p_idle")),
                         self.sym("p_idle"))
        self.assert_preserved(z, regs)
        self.assertEqual((self.bank(z), self.tops(z, pid)), (bank, tops))
        flags = self.live(z, pid)
        self.assertEqual(flags[ours >> 3] & 0xC0, 0x80)
        for view in (stacked, other, left):
            self.assertEqual(flags[view >> 3] & 0xC0, 0, view)
        self.assertEqual(self.kbytes(z, "_kos_event_in_handler", 1)[0],
                         0)
        self.assertNotEqual(cached(z), self.image_addr(pid))  # ours shows
        self.shows(z, CLOSE, ours, (9, 10))
        self.assertEqual(cached(z), self.image_addr(pid))
        self.assertGreater(z.nmi_count, 10)
        self.assertEqual(self.kword(z, "t_rt_count"), z.nmi_count)

    def test_nested_exec_keeps_the_parents_views(self):
        """The parent has views open in both zones across EXEC; the
        child opens views of its own and exits with them open: the
        parent's exact bank comes back and the child's records are free.
        A later child on the same pid cannot open or release them."""
        z = self.zoned()
        a = self.alloc(z, 0x4000)
        self.write(z, a, 0, 0x1000, pattern(4, 0x40))
        m = self.alloc(z, 0x2000)
        self.write(z, m, 0, 0x1000, pattern(5, 0x40))
        view = self.prepare(z, a, 0, 1, 1)[0]
        second = self.prepare(z, m, 0, 2, 1)[0]
        self.shows(z, OPEN, view, (9, 10))
        self.shows(z, OPEN, second, (11,))
        bank, tops = self.bank(z), self.tops(z, 0)
        pool = self.pool(z)
        before = self.exec_child(z)
        child = self.running(z)
        self.assertEqual(self.field(z, child, 37, 8),
                         bytes(8))
        self.plan(z, child)
        self.refused(z, OPEN, view, EINVAL)  # parent has no authority here
        c = self.alloc(z, 0x2000)
        ids = [self.prepare(z, c, 0, zone, 1)[0] for zone in (1, 2, 2)]
        self.shows(z, OPEN, ids[0], (9, 10))
        self.shows(z, OPEN, ids[1], (11,))
        self.assertEqual(ids[:2], [view, second])
        self.refused(z, OPEN, view, EBUSY)  # the child has its own open row
        self.assertEqual(self.pool(z, 0), pool)
        self.assertEqual(len(self.live(z, child)), 3)
        self.exit(z, 0x5151)
        self.assert_preserved(z, before)
        self.assertEqual(z.h << 8 | z.l, 0x5151)
        self.assertEqual((self.bank(z), self.tops(z, 0)), (bank, tops))
        self.assertEqual(self.live(z, child), {})
        self.assertEqual(self.field(z, child, 37, 8),
                         bytes(8))
        self.assertEqual(self.get(z, 0x2000, 0x40), pattern(4, 0x40))
        self.assertEqual(self.get(z, 0x6000, 0x40), pattern(5, 0x40))
        self.assertNotEqual(cached(z), self.image_addr(0))
        # The parent's records are as they were; the child's are free.
        pool_now = self.pool(z)
        for i in range(VIEW_MAX):
            record = pool[i * VIEW_SIZE:(i + 1) * VIEW_SIZE]
            if record[0] & 7:
                self.assertEqual(pool_now[i * VIEW_SIZE:(i + 1) * VIEW_SIZE],
                                 record)
        # The next child on that pid: the old ids are dead.
        self.exec_child(z)
        self.assertEqual(self.running(z), child)
        self.plan(z, child)
        for old in ids:
            with self.subTest(view=old):
                self.refused(z, OPEN, old, EINVAL)
                self.fails(z, RELEASE, bytes([old, 0]), EINVAL)
        self.exit(z, 0)
        self.shows(z, CLOSE, second, (11,))
        self.shows(z, CLOSE, view, (9, 10))
        self.assertEqual(cached(z), self.image_addr(0))
        self.assert_program_context(z, 0)

    def test_free_refuses_an_open_view_and_releases_prepared_ones(self):
        z = self.zoned()
        a = self.alloc(z, 0x4000)
        b = self.alloc(z, 0x2000)
        shown = self.prepare(z, a, 0, 1, 1)[0]
        spare = self.prepare(z, a, PAGE, 2, 1)[0]
        keep = self.prepare(z, b, 0, 2, 1)[0]
        self.shows(z, OPEN, shown, (9, 10))
        pool = self.pool(z)
        self.fails(z, FREE, le16(a), EBUSY)
        self.assertEqual(self.pool(z), pool)
        self.shows(z, CLOSE, shown, (9, 10))
        self.ok(z, FREE, le16(a))
        self.assertEqual(set(self.live(z, 0)), {keep >> 3})
        for stale in (shown, spare):
            with self.subTest(view=stale):
                self.refused(z, OPEN, stale, EINVAL)
                self.fails(z, RELEASE, bytes([stale, 0]), EINVAL)
        self.shows(z, OPEN, keep, (11,))
        self.shows(z, CLOSE, keep, (11,))

    def test_rollback_releases_the_slots_views(self):
        """A failed EXEC rolls the child's slot back: views left on that
        pid's records and its zone row are released with it."""
        z = self.boot()
        while self.free_pages(z) >= 7:
            self.alloc(z, 0xE000)
        pid = 1
        record = bytes([0x83, 1, 0, 0, 9, 2, 0x50, 0x51, 0, 0, 0, 0])
        at = self.view_base(z, pid)
        z.phys[at:at + VIEW_SIZE] = record
        self.plan(z, pid)
        self.fails(z, EXEC, le16(0x0600) + le16(1) + le16(0) + le16(0),
                   ENOSPC)
        self.assertEqual(self.live(z, pid), {})
        self.assertEqual(self.field(z, pid, 37, 8),
                         bytes(8))


class TestViewPrepareRange(ViewCase):
    """SYS_VIEW_PREPARE's 24-bit offset: every high byte of 2 or more is
    past 128 KiB and refused before it becomes a page index, and a high
    byte of 0 or 1 is checked against the object's own length."""

    def test_offsets_are_checked_in_every_high_byte_class(self):
        z = self.zoned()
        for units in (4, 12, 16):
            handle = self.alloc(z, units, UNITS)
            end = units * PAGE
            for offset in (0, end - 1, 0x10000 - 1, 0x10000, 0x17FFF,
                           0x18000, 0x1FFFF, 0x20000, 0x2FFFF, 0x30000,
                           0x40000, 0x5A000, 0x7E000, 0x80000, 0xF0000,
                           0xFF0000, 0xFFFFFF):
                with self.subTest(units=units, offset=hex(offset)):
                    block = self.prepare_block(handle, offset, 1, 1)
                    if offset < end:
                        view, _addr, _span = self.prepare(z, handle,
                                                          offset, 1, 1)
                        record = self.record(z, view)
                        page = offset >> 13
                        self.assertEqual(record[6], self.object_page(
                            z, handle, page))
                        self.ok(z, RELEASE, bytes([view, 0]))
                    else:
                        pool = self.pool(z)
                        self.fails(z, PREPARE, block, EINVAL)
                        self.assertEqual(self.pool(z), pool)

    def object_page(self, z, handle, page):
        """The SRAM page behind `page` of `handle` (read back through a
        one-byte XMEM_READ of a marked page)."""
        marker = bytes([0xA5, page]) + le16(handle)
        self.write_at(z, handle, page * PAGE, 0x0800, marker)
        for phys in range(0x80, 0x100):
            if bytes(z.phys[phys * PAGE:phys * PAGE + 4]) == marker and \
                    self.owners(z)[phys - 0x80] == 1:
                return phys
        self.fail("page %d of %04Xh not found" % (page, handle))

    def test_a_code_zone_takes_no_prepared_view(self):
        z = self.boot()
        self.plan(z, 0, (0x80 | (2 << 3) | 1, ZONE2, 0, 0))
        handle = self.alloc(z, 0x4000)
        pool = self.pool(z)
        self.fails(z, PREPARE, self.prepare_block(handle, 0, 1, 1), EINVAL)
        self.assertEqual(self.pool(z), pool)
        self.prepare(z, handle, 0, 2, 1)


class TestViewReplace(ViewCase):
    """RST 28h REPLACE (H = 5, L = the new view, E = the replaced one):
    one operation swaps a zone's top view for another of the same zone."""

    def replace(self, z, new, old):
        z.e = old
        return self.vector(z, REPLACE, new)

    def test_replace_swaps_the_top_over_the_same_view_below(self):
        z = self.zoned()
        a, b, c = (self.alloc(z, 0x4000) for _ in range(3))
        for handle, seed in ((a, 1), (b, 2), (c, 3)):
            self.write_at(z, handle, 0, 0x0800, pattern(seed, 0x40))
        va, vb, vc = (self.prepare(z, h, 0, 1, 1)[0] for h in (a, b, c))
        own = self.get(z, 0x2000, 0x40)
        self.shows(z, OPEN, va, (9, 10))
        before = hardware(z)
        z.e = va
        self.shows(z, REPLACE, vb, (9, 10))
        self.assertEqual(self.get(z, 0x2000, 0x40), pattern(2, 0x40))
        changed = {r for r in range(17) if hardware(z)[r] != before[r]}
        self.assertEqual(changed, {9, 10})
        self.assertEqual(self.record(z, va)[0], va & 7)          # closed
        self.assertEqual(self.record(z, vb)[0], 0x80 | (vb & 7))
        self.assertEqual(self.record(z, vb)[2], 0)               # below
        self.assertEqual(self.field(z, 0, 41, 1)[0], vb)
        self.assertEqual(cached(z) >> 8, 0)
        # Over a view below: the below link is the replaced view's.
        self.shows(z, OPEN, va, (9, 10))
        z.e = va
        self.shows(z, REPLACE, vc, (9, 10))
        self.assertEqual(self.record(z, vc)[2], vb)
        self.shows(z, CLOSE, vc, (9, 10))
        self.assertEqual(self.get(z, 0x2000, 0x40), pattern(2, 0x40))
        self.shows(z, CLOSE, vb, (9, 10))
        self.assertEqual(self.get(z, 0x2000, 0x40), own)
        self.assertEqual(cached(z), self.image_addr(0))

    def test_replace_refuses_before_anything_changes(self):
        z = self.zoned()
        a, b, c = (self.alloc(z, 0x2000) for _ in range(3))
        va, vb, vc = (self.prepare(z, h, 0, 1, 1)[0] for h in (a, b, c))
        other = self.prepare(z, c, 0, 2, 1)[0]
        stale = self.prepare(z, c, 0, 1, 1)[0]
        self.ok(z, RELEASE, bytes([stale, 0]))
        self.shows(z, OPEN, va, (9, 10))
        self.shows(z, OPEN, vb, (9, 10))
        for new, old, error in (
                (vc, va, EBUSY),          # the replaced view is not the top
                (va, vb, EBUSY),          # the new view is open
                (stale, vb, EINVAL),      # a stale new view
                (0, vb, EINVAL),
                (other, vb, EINVAL),      # the new view's zone shows none
                (vc, stale, EBUSY),       # not the top of the new view's
                (vc, other, EBUSY),       # zone: stale, closed, another
                (vc, 0, EBUSY),           # zone's or no view at all
                (vc, 0x80 | vb, EBUSY)):
            with self.subTest(new=new, old=old):
                z.e = old
                self.refused(z, REPLACE, new, error)
        for op in (3, 4, 6, 0xFF):
            with self.subTest(op=op):
                z.e = vb
                self.refused(z, op, vc, EINVAL)
        # Another process's views.
        self.exec_child(z)
        self.plan(z, self.running(z))
        z.e = vb
        self.refused(z, REPLACE, vc, EINVAL)

    def test_a_handler_replaces_only_its_own_views(self):
        z = self.boot()
        z.rt_hz = 40000
        self.exec_child(z)
        pid = self.running(z)
        self.plan(z, pid)
        a, b, c = (self.alloc(z, 0x2000) for _ in range(3))
        va, vb, vc = (self.prepare(z, h, 0, 1, 1)[0] for h in (a, b, c))
        self.shows(z, OPEN, va, (9, 10))
        bank = self.bank(z)
        self.arm_event(z, pid)
        self.take_irq(z)
        self.run_to(z, ("p_event",))
        z.e = va
        self.refused(z, REPLACE, vb, EINVAL)      # opened outside
        self.shows(z, OPEN, vb, (9, 10))
        z.e = vb
        self.shows(z, REPLACE, vc, (9, 10))
        self.assertEqual(self.record(z, vc)[0] & 0xC0, 0xC0)
        self.assertEqual(self.record(z, vc)[2], va)
        self.assertEqual(self.event_return(z, ("p_event", "p_idle")),
                         self.sym("p_idle"))
        self.assertEqual(self.bank(z), bank)
        self.assertEqual(self.record(z, vc)[0] & 0xC0, 0)
        self.assertEqual(self.record(z, va)[0] & 0xC0, 0x80)


PROCESS_SIZE = 256                    # generated process page stride
XMEM_ENTRY, XMEM_OBJECTS = 26, 32     # kernel/syscall/xmem.c
SEG_INFO_SIZE = 12                    # abi/kos/seg.h,
VIEW_CODE = 0x08                      # view.h KOS_VIEW_CODE
STORE_PAGES = 9    # a maximal primary or 65535-byte segment plus metadata


class LoaderCase(ViewCase):
    """The container loader (process_prepare) on the image's FILE store:
    the test writes a format-4 container into SRAM pages it reserves and
    EXEC loads it."""

    @classmethod
    def setUpClass(cls):
        super().setUpClass()
        cls.image_bytes = bytes(cls.rom[0x0100:cls.syms["p_end"]])
        cls.fixtures = {f["name"]: f for f in
                        fixtures.build_fixtures(cls.image_bytes)}

    def boot(self):
        z = super().boot()
        # The store's pages: an object of the depth-1 program's.
        handle = self.alloc(z, STORE_PAGES, UNITS)
        self.store = [o for o in self.objects(z)
                      if o[0] == handle >> 4][0][7]
        at = kphys(self.sym("_process_test_store_pages"))
        z.phys[at:at + len(self.store)] = bytes(self.store)
        return z

    def install(self, z, data):
        self.assertLessEqual(len(data), STORE_PAGES * PAGE)
        for i in range(0, len(data), PAGE):
            base = self.store[i // PAGE] * PAGE
            chunk = data[i:i + PAGE]
            z.phys[base:base + len(chunk)] = chunk
        at = kphys(self.sym("_process_test_store_size"))
        z.phys[at:at + 4] = len(data).to_bytes(4, "little")
        self.poke(z, "_process_test_calls", 0)
        self.poke(z, "_process_test_fail_at", 0)

    def poke(self, z, name, *values):
        at = kphys(self.sym(name))
        z.phys[at:at + len(values)] = bytes(values)

    def objects(self, z):
        """The live xmem entries: (pid, count, type, seg, zone, pages)."""
        out = []
        for pid in range(32):
            states = self.kbytes(z, "_private_objects", 32, 40 + 32 * pid)
            for i, state in enumerate(states):
                if not state & 128:
                    continue
                start = self.object_base(z, pid) + XMEM_ENTRY * i
                e = bytes(z.phys[start:start + XMEM_ENTRY])
                self.assertEqual((e[1], e[2]), (pid, state & 7))
                out.append((i, e[1], e[2], e[3], e[5], e[24], e[25],
                            e[8:8 + e[3]]))
        return out

    def everything(self, z, exact=True):
        """What a refused load leaves as it was: the slots, page owners,
        objects, views, zone rows, CWD slots, bound handles, DAT images and
        the parent's mapping (self.state).  `exact`: the process table, the
        view pool and every DAT image byte for byte (a load refused before
        it reserved anything); else the slot states, the running process's
        table entry and image and the live view records (a released record
        keeps its generation, a free slot its last image)."""
        table = self.field(z, 0, 0, PROCESS_SIZE * 32)
        pool = self.pool(z)
        images = tuple(self.image(z, i) for i in range(32))
        if not exact:
            images = self.image(z, self.running(z))
            running = self.running(z)
            table = (self.states(z),
                     table[running * PROCESS_SIZE:
                           (running + 1) * PROCESS_SIZE])
            pool = [pool[i * VIEW_SIZE:(i + 1) * VIEW_SIZE]
                    for i in range(VIEW_MAX) if pool[i * VIEW_SIZE] & 7]
        return (table, self.owners(z), self.objects(z), pool,
                tuple(self.field(z, i, 37, 8) for i in range(32)),
                self.kbytes(z, "_process_test_cwd_live", 1),
                self.kbytes(z, "_process_test_bound", 1), images, self.state(z))

    def exec_block(self):
        return le16(0x0600) + le16(1) + le16(0) + le16(0)

    def load(self, z, name):
        """EXEC of fixture `name`; the child at its idle loop."""
        self.install(z, self.fixtures[name]["data"])
        parent = self.running(z)
        self.call(z, EXEC, self.exec_block(), stops=("p_idle", "p_return"))
        self.assertEqual(z.pc, self.sym("p_idle"),
                         "EXEC refused: %02Xh" % z.a)
        self.assertNotEqual(self.running(z), parent)
        return self.running(z)

    def refuse(self, z, data, error, exact=True):
        """EXEC of `data` is refused with `error` and changes nothing."""
        self.install(z, data)
        before = self.everything(z, exact)
        self.call(z, EXEC, self.exec_block())
        self.assertEqual((z.f & 1, z.a), (1, error))
        self.assertEqual(self.everything(z, exact), before)

    def seg_info(self, z, ident):
        self.ok(z, SEG_INFO, bytes([ident, 0]) + le16(0x0700))
        r = self.get(z, 0x0700, SEG_INFO_SIZE)
        return {"size": r[0] | r[1] << 8, "kind": r[2], "state": r[3],
                "handle": r[4] | r[5] << 8, "zone": r[6], "view": r[7],
                "base": r[8] | r[9] << 8, "flags": r[10] | r[11] << 8}


def code_of(name):
    """An EXE_EXEC_ERR_* name as the error byte EXEC returns."""
    return (-exepack.CODE_BY_NAME[name]) & 0xFF


class TestExeLoader(LoaderCase):
    def test_every_container_is_judged_as_the_host_judges_it(self):
        """Host/target parity: each fixture's refusal code (or a clean
        load) on the loader, with nothing changed by a refusal."""
        z = self.boot()
        for name, fixture in sorted(self.fixtures.items()):
            with self.subTest(name=name):
                try:
                    exepack.validate_image(fixture["data"])
                    host = None
                except exepack.ExeError as exc:
                    host = exc.code
                self.assertEqual(host, fixture["code"])
                if fixture["code"] is not None:
                    self.refuse(z, fixture["data"], code_of(fixture["code"]))
                    self.assertEqual(self.kword(z, "_process_test_exec_result"),
                                     exepack.CODE_BY_NAME[fixture["code"]]
                                     & 0xFFFF)
                else:
                    before = self.everything(z, False)
                    self.load(z, name)
                    self.exit(z, 0x1234)
                    self.assertEqual(z.h << 8 | z.l, 0x1234)
                    after = self.everything(z, False)
                    # A successful collection advances the notification
                    # sequence and consumes the saved CPU and wait cells.
                    # Preserve the exact checks on every refused launch.
                    old, new = before[0][1], after[0][1]
                    seq = lambda row: int.from_bytes(row[148:152], "little")
                    self.assertEqual(seq(new), seq(old) + 1)
                    for a, b in ((21,29), (37,62), (74,148), (152,256)):
                        self.assertEqual(old[a:b], new[a:b])
                    self.assertEqual(before[0][0], after[0][0])
                    self.assertEqual(before[1:], after[1:])

    def test_segments_load_at_their_bytes_with_one_code_view_each(self):
        z = self.boot()
        free = self.free_pages(z)
        pid = self.load(z, "zones.exe")
        image = self.image(z, pid)
        rows = fixtures.SYSTEM_SEGMENTS
        # 2 own pages (5 lie under zones) and 3 + 1 + 1 + 1 + 2 segment pages.
        self.assertEqual(free - self.free_pages(z), 2 + 8)
        objects = [o for o in self.objects(z) if o[1] == pid]
        self.assertEqual(len(objects), 5)
        views = {}
        for ident, (row, payload) in enumerate(rows, 1):
            with self.subTest(segment=ident):
                info = self.seg_info(z, ident)
                kind = row.get("kind", exepack.KIND_DATA)
                zone = row.get("zone", 0)
                bss = row.get("bss_size", 0)
                index = info["handle"] >> 4
                obj = [o for o in objects if o[0] == index][0]
                pages = obj[7]
                self.assertEqual(info["size"], len(payload) + bss)
                self.assertEqual((info["kind"], info["state"], info["zone"],
                                  info["base"], info["flags"]),
                                 (kind, 1, zone, row.get("link_base", 0), 0))
                self.assertEqual(obj[6], zone)
                self.assertEqual(len(pages), -(-(len(payload) + bss) // PAGE))
                # The payload byte for byte at object offset 0, then BSS 0.
                data = b"".join(bytes(z.phys[p * PAGE:(p + 1) * PAGE])
                                for p in pages)
                self.assertEqual(data[:len(payload)], payload)
                self.assertEqual(data[len(payload):len(payload) + bss],
                                 bytes(bss))
                if kind == exepack.KIND_DATA:
                    self.assertEqual(info["view"], 0)
                    continue
                view = info["view"]
                record = self.record(z, view)
                byte = fixtures.SYSTEM_ZONES[zone - 1]
                first, width = byte & 7, (byte >> 3) & 7
                own = list(image[first:first + width])
                self.assertEqual(record[0], 0x80 | VIEW_CODE | (view & 7))
                self.assertEqual(record[1:6], bytes(
                    [zone, 0, index, 8 + first, width]))
                self.assertEqual(list(record[6:6 + width]),
                                 list(pages) + own[len(pages):])
                views[ident] = view
                # Reusable: the same id every time it is asked for.
                self.assertEqual(self.seg_info(z, ident)["view"], view)
        self.assertEqual(len(set(views.values())), 3)
        # No CODE segment shows by default: the zones hold the own pages.
        self.assertEqual(hardware(z)[8:15], tuple(image[:7]))
        self.exit(z, 0)
        self.assertEqual(self.free_pages(z), free)
        self.assertEqual([o for o in self.objects(z) if o[1] == pid], [])
        for view in views.values():
            self.assertEqual(self.record(z, view, pid)[0] & 0xC7, 0)

    def test_code_views_and_segment_handles_refuse_the_data_operations(self):
        z = self.boot()
        pid = self.load(z, "zones.exe")
        code = self.seg_info(z, 1)
        data = self.seg_info(z, 4)
        blob = self.seg_info(z, 5)
        view = code["view"]
        state = self.everything(z)
        self.refused(z, OPEN, view, EBUSY)
        self.refused(z, CLOSE, view, EBUSY)
        z.e = 0
        self.refused(z, REPLACE, view, EBUSY)
        self.fails(z, RELEASE, bytes([view, 0]), EBUSY)
        for info in (code, data, blob):
            self.fails(z, FREE, le16(info["handle"]), EINVAL)
        # A CODE zone takes no prepared view, of any object.
        mine = self.alloc(z, 0x2000)
        state = self.everything(z)
        for zone in (1, 2):
            self.fails(z, PREPARE, self.prepare_block(code["handle"], 0,
                                                      zone, 1), EINVAL)
            self.fails(z, PREPARE, self.prepare_block(mine, 0, zone, 1),
                       EINVAL)
        self.assertEqual(self.everything(z), state)
        # The segments are memory the program may read by handle, and its
        # DATA zone takes views of them.
        payload = fixtures.SYSTEM_SEGMENTS[0][1]
        self.assertEqual(self.read(z, code["handle"], 0x1230, 0x0800, 16),
                         payload[0x1230:0x1240])
        v = self.prepare(z, data["handle"], 0, 3, 0x40)[0]
        self.shows(z, OPEN, v, (13,))
        self.assertEqual(self.get(z, 0xA000, 0x40),
                         fixtures.SYSTEM_SEGMENTS[3][1])
        z.e = v
        self.refused(z, REPLACE, view, EBUSY)
        self.shows(z, CLOSE, v, (13,))
        self.assertEqual(self.record(z, view)[0] & 0xF8, 0x80 | VIEW_CODE)
        self.assertEqual(pid, self.running(z))

    def test_a_low_stack_launches_at_its_top(self):
        """A stack_top below E000h: the launch sets SP to it, the entry
        sees top - 2 with the raw-return trap above it, the program's
        crossings return on that stack, and a raw RET exits KOS_EFAULT."""
        z = self.boot()
        data = self.fixtures["low-stack.exe"]["data"]
        fields, geometry = exepack.validate_image(data)
        self.assertEqual((geometry["stack_top"], geometry["stack_base"]),
                         (0x4000, 0x3E00))
        state = self.state(z)
        owners = self.owners(z)
        pid = self.load(z, "low-stack.exe")
        self.assertEqual(z.sp, 0x3FFE)
        trap = self.sym("kos_process_return_trap")
        self.assertEqual(self.get(z, 0x3FFE, 2), le16(trap))
        # The stack is the child's page 1, no zone's (zone 1: pages 2-5).
        self.assertEqual(self.tops(z, pid), bytes(4))
        before = self.call(z, SEG_INFO, bytes([1, 0]) + le16(0x0700))
        self.assertEqual((z.f & 1, z.a), (1, EINVAL))
        self.assert_preserved(z, before)
        self.assertEqual(z.sp, 0x3FFE)
        z.pc = self.sym("p_ret")
        self.run_to(z, ("p_return",))
        self.assertEqual((z.h << 8 | z.l, z.f & 1), (EFAULT, 0))
        self.assertEqual(self.state(z), state)
        self.assertEqual(self.owners(z), owners)
        self.assertEqual(self.running(z), 0)

    def test_unsupported_format_and_board_are_refused(self):
        z = self.boot()
        old = self.fixtures["invalid-format.exe"]["data"]
        self.assertEqual(old[4],
                         3)
        self.refuse(z, old, code_of("EXE_EXEC_ERR_FORMAT"))
        self.refuse(z, self.fixtures["invalid-board.exe"]["data"],
                    code_of("EXE_EXEC_ERR_BOARD"))


class TestChildLoad(LoaderCase):
    """Observe only the actual loaded process and its permanent home mapping."""

    def start_load(self, z, image):
        self.install(z, image)
        self.ok(z, START, self.exec_block() + bytes(5))
        token = self.get(z, ARGS, 5)
        self.assertEqual(self.running(z), 0)
        self.assertEqual(self.kbytes(z, "_process_test_bound", 1), b"\1")
        self.assertEqual(self.field(z, token[0], 251, 1), b"\1")
        return token

    def test_start_returns_before_any_payload_and_reserves_closed_views(self):
        z = self.boot()
        free = self.free_pages(z)
        token = self.start_load(z, self.fixtures["zones.exe"]["data"])
        self.assertEqual(free - self.free_pages(z), 2 + 8)
        self.assertEqual(self.kbytes(z, "_process_test_calls", 1)[0], 5)
        views = self.pool(z, token[0])
        live = [views[i] for i in range(0, len(views), VIEW_SIZE) if views[i] & 7]
        self.assertEqual(len(live), 3)
        self.assertTrue(all(0 < value < 8 for value in live))
        base = self.image(z, token[0])[0] * PAGE
        self.assertEqual(bytes(z.phys[base+0x1c0:base+0x1c5]), b"\x3e\xf6\xf7\x18\xfb")
        self.fails(z, 0xf6, b"", ENOSYS)
        self.call(z, WAIT, token + b"\0", stops=("p_idle",))
        self.assertEqual(self.running(z), token[0])
        self.assertEqual(self.kbytes(z, "_process_test_bound", 1), b"\0")
        self.fails(z, 0xf6, b"", ENOSYS)
        self.exit(z, 0xffff)
        self.assertEqual((z.f & 1, z.h, z.l), (0, 255, 255))
        self.fails(z, WAIT, token + b"\0", 0x15)

    def test_interrupted_bootstrap_and_final_transfer(self):
        z = self.boot()
        token = self.start_load(z, self.fixtures["zones.exe"]["data"])
        # Yield instead of blocking so the timer can switch to a live peer.
        self.put(z, ARGS, bytes(5) + b"\6")
        z.a, z.hl, z.pc = WAIT, ARGS, self.sym("p_call")
        reason, _ = z.run(LIMIT, StopSet([0x1c0]), check_first=False)
        self.assertEqual((reason, z.pc, z.sp, self.running(z)), ("stop", 0x1c0, 0x1fe, token[0]))
        self.set_regs(z, 113)
        names = REGS + ("a", "f", "hl", "sp", "pc", "iff1")
        for target in (0x1c0, 0x1c2, 0x1c3):
            if z.pc != target:
                self.assertEqual(z.run(LIMIT, StopSet([target]))[0], "stop")
            saved = tuple(getattr(z, n) for n in names)
            working = hardware(z)[8:]
            z.nmi_pending = True
            z.step()
            self.assertEqual((z.pc, z.sp), (0x66, 0x1fc))
            self.assertEqual(z.run(256, StopSet([target]))[0], "stop")
            self.assertEqual(tuple(getattr(z, n) for n in names), saved)
            for _ in range(4):
                TestScheduling.tick(self, z)
                if self.running(z) == 0:
                    break
            self.assertEqual(self.running(z), 0)
            # Resume after an actual switch. Tick() normally expects an idle
            # application peer, so stop explicitly on the saved loop PC.
            self.put(z, ARGS, bytes(5) + b"\6")
            z.a, z.hl, z.pc = WAIT, ARGS, self.sym("p_call")
            self.assertEqual(z.run(LIMIT, StopSet([target]))[0], "stop")
            self.assertEqual(self.running(z), token[0])
            self.assertEqual(tuple(getattr(z, n) for n in names), saved)
            self.assertEqual(hardware(z)[8:], working)
        self.run_to(z, ("_kos_process_load_finish",))
        top = self.sym("kos_gate_stack_top")
        for sp in (top-12, top):
            self.assertEqual((z.sp, z.mapper.dat_bank, bool(z.iff1)), (sp, 0, False))
            mapping = hardware(z), mirror(z)
            resume = z.pc
            z.nmi_pending = True
            z.step()
            self.assertEqual((z.pc, z.sp), (0x66, sp-2))
            self.assertEqual(z.run(256, StopSet([resume]))[0], "stop")
            self.assertEqual((z.sp, bool(z.iff1), hardware(z), mirror(z)),
                             (sp, False, *mapping))
            z.step()
        self.assertEqual((z.pc, z.sp), (self.sym("_kos_process_launch"), top))
        self.assertEqual(self.field(z, token[0], 251, 1), b"\0")
        self.assertEqual(self.kbytes(z, "_process_test_bound", 1), b"\0")
        self.run_to(z, ("p_idle",))
        self.assertEqual(self.running(z), token[0])

    def test_exclusive_abandons_held_source_and_segment_reservations(self):
        z = self.boot()
        before = self.owners(z), self.objects(z)
        self.install(z, self.fixtures["plain.exe"]["data"])
        leader = TestScheduling.start_job(self, z, 4)
        self.assertEqual((leader[0], self.running(z)), (1, 1))
        self.install(z, self.fixtures["zones.exe"]["data"])
        held = TestScheduling.start_job(self, z)
        self.assertEqual((held[0], self.states(z)[2]), (2, 6))
        self.assertEqual(self.field(z, 2, 251, 1), b"\1")
        self.assertEqual(self.kbytes(z, "_process_test_bound", 1), b"\1")
        self.exit(z, 0x7123)
        self.assertEqual(self.states(z)[2], 0)
        self.assertEqual(self.ok(z, WAIT, leader + b"\0"), 0x7123)
        self.assertEqual(self.kbytes(z, "_process_test_bound", 1), b"\0")
        self.assertEqual((self.owners(z), self.objects(z)), before)
        self.assertFalse(any(self.pool(z)[i] & 7 for i in range(0, len(self.pool(z)), VIEW_SIZE)))

    def test_full_size_segment_and_bss(self):
        for length in (1, 0xffff):
            with self.subTest(length=length):
                z = self.boot()
                before = self.owners(z)
                data = fixtures.payload(13, length)
                body = fixtures.container(self.image_bytes,
                                          segments=[({"bss_size": 0xffff-length}, data)])
                token = self.start_load(z, body)
                self.call(z, WAIT, token + b"\0", stops=("p_idle",))
                info = self.seg_info(z, 1)
                self.assertEqual(info["size"], 0xffff)
                pages, = [o[7] for o in self.objects(z) if o[1] == token[0]]
                self.assertEqual(len(pages), 8)
                actual = b"".join(bytes(z.phys[p*PAGE:(p+1)*PAGE]) for p in pages)
                self.assertEqual(actual[:0xffff], data + bytes(0xffff-length))
                self.exit(z, 7)
                self.assertEqual(self.owners(z), before)

    def test_terminal_read_fault_done_and_blocked_cross_page(self):
        for mode in ("done", "blocked", "callback", "masked"):
            with self.subTest(mode=mode):
                z = self.boot()
                before = self.owners(z)
                token = self.start_load(z, self.fixtures["plain.exe"]["data"])
                # Short image fits entirely in the final prefix read.
                self.poke(z, "_process_test_fail_at", 4)
                self.poke(z, "_process_test_fail_result", 0, 0)
                if mode == "done":
                    self.ok(z, WAIT, bytes(5) + b"\6")
                    self.assertEqual(self.states(z)[token[0]], 5)
                # RST PC then AF puts the two AF bytes at 3FFFh and 4000h.
                z.sp = 0x4003
                self.put(z, ARGS, token + bytes([mode == "done"]))
                z.a, z.h, z.l, z.pc = WAIT, ARGS >> 8, 0, self.sym("p_call")
                z.iff1 = z.iff2 = mode != "masked"
                if mode == "callback":
                    self.run_to(z, ("_process_load_step",))
                    self.arm_event(z, 0)
                    self.run_to(z, ("p_event",))
                    self.event_return(z, ("p_return",))
                else:
                    self.run_to(z, ("p_return",))
                self.assertEqual((z.f & 1, z.a, z.h, z.l), (1, 0x1b, 0, 0))
                self.assertEqual((z.sp, bool(z.iff1)), (0x4003, mode != "masked"))
                self.assertEqual(self.owners(z), before)
                self.assertEqual(self.kbytes(z, "_process_test_bound", 1), b"\0")
                self.fails(z, WAIT, token + b"\0", 0x15)

    def test_primary_prefix_crossings_and_highest_admitted_byte(self):
        for length, bss in ((1, 0), (1, 256), (255, 1), (255, 2), (256, 2080),
                            (257, 0), (8191, 8194), (0xdf00-10, 0)):
            with self.subTest(length=length, bss=bss):
                z = self.boot()
                image = b"\xc9" + pattern(9, length-1)
                body = fixtures.container(image, bss_size=bss, stack_size=10)
                token = self.start_load(z, body)
                self.call(z, WAIT, token + b"\0", stops=("p_entry",))
                self.assertEqual((self.running(z), hardware(z)[-1]), (token[0], CTL_WORKING))
                self.assertEqual((z.h, z.l, z.sp, bool(z.iff1)), (0, 0x80, 0xdffe, True))
                self.assertEqual(self.get(z, 0x100, length+bss), image + bytes(bss))
                self.assertEqual(self.get(z, z.sp, 2), le16(self.sym("kos_process_return_trap")))
                self.run_to(z, ("p_return",))
                self.assertEqual((z.f & 1, z.h, z.l), (0, 0, EFAULT))


class TestExeLoaderRollback(LoaderCase):
    """Refusal rolls back before publication. A late failure consumes one
    child result and restores all resource ownership and parent mappings."""

    NAME = "zones.exe"

    def test_a_failed_file_call_at_every_step_rolls_back(self):
        z = self.boot()
        self.load(z, self.NAME)
        calls = self.kbytes(z, "_process_test_calls", 1)[0]
        ops = self.kbytes(z, "_process_test_ops", calls)
        self.exit(z, 0)
        self.assertGreater(calls, 10)
        self.assertLessEqual(calls, 160)
        # META, SEEK, header, SEEK, table. All subsequent reads and seeks
        # belong to the admitted child, including final prefix restoration.
        self.assertEqual(ops[:5], bytes([3, 2, 0, 2, 0]))
        data = self.fixtures[self.NAME]["data"]
        for n in range(1, calls + 1):
            results = [(0x10000 - EIO, EIO)]
            if ops[n - 1] == 0:                  # KFILE_OP_READ: short
                results.extend((count, code_of("EXE_EXEC_ERR_READ")) for count in (0, 1))
            for value, error in results:
                with self.subTest(call=n, op=ops[n - 1], value=value):
                    self.install(z, data)
                    self.poke(z, "_process_test_fail_at", n)
                    at = kphys(self.sym("_process_test_fail_result"))
                    z.phys[at:at + 2] = le16(value)
                    before = self.everything(z, False)
                    self.call(z, EXEC, self.exec_block())
                    # The header's short read is a short file.
                    if value in (0, 1) and n - 1 == ops.index(0):
                        error = code_of("EXE_EXEC_ERR_FILESIZE")
                    if n <= 5:
                        self.assertEqual((z.f & 1, z.a), (1, error))
                        self.assertEqual(self.everything(z, False), before)
                    else:
                        self.assertEqual((z.f & 1, z.a, z.h, z.l), (1, 0x1B, 0, 0))
                        after = self.everything(z, False)
                        self.assertEqual(after[1:], before[1:])
                        self.assertEqual(after[0][0], before[0][0])
                        old, new = before[0][1], after[0][1]
                        for a, b in ((21, 29), (37, 62), (74, 148), (152, 256)):
                            self.assertEqual(old[a:b], new[a:b])
                        self.assertEqual(int.from_bytes(new[148:152], "little"),
                                         int.from_bytes(old[148:152], "little") + 1)

    def test_a_refused_cwd_slot_rolls_back(self):
        """Namespace refusal follows reservation and releases every resource."""
        z = self.boot()
        data = self.fixtures[self.NAME]["data"]
        self.poke(z, "_process_test_cwd_fail", 1)
        self.refuse(z, data, ENOSPC, False)
        self.poke(z, "_process_test_cwd_fail", 0)
        self.load(z, self.NAME)

    def test_page_exhaustion_at_every_page_rolls_back(self):
        """With k free pages the load needs 2 for the program, then 3, 1,
        1, 1 and 2 for the segments: below 2 the pages are refused
        (ENOSPC), below 10 a segment (EXE_EXEC_ERR_NOSPACE)."""
        data = self.fixtures[self.NAME]["data"]
        for k in range(0, 11):
            with self.subTest(free=k):
                z = self.boot()
                while self.free_pages(z) > k:
                    take = min(16, self.free_pages(z) - k)
                    self.alloc(z, take, UNITS)
                if k < 2:
                    self.refuse(z, data, ENOSPC, False)
                elif k < 10:
                    self.refuse(z, data, code_of("EXE_EXEC_ERR_NOSPACE"),
                                False)
                else:
                    self.install(z, data)
                    self.load(z, self.NAME)

    def child_refusal(self, z, data, target, spare, error):
        """Inject a refused child reservation after exactly spare successes.

        A format-4 image cannot request 32 segments or 16 CODE views.
        Simulate the unavailable reservation at the actual manager call.
        Physical page allocation, unwind and all earlier rows run normally.
        """
        self.install(z, data)
        before = self.everything(z, False)
        self.call(z, EXEC, self.exec_block(), stops=(target,))
        for i in range(spare + 1):
            if i:
                self.run_to(z, (target,))
            self.assertEqual(z.mapper.physical(z.pc), 0x88 * PAGE + z.pc)
            self.assertEqual(z.a, 1)
        if target == "_private_create":
            self.assertEqual(len([o for o in self.objects(z) if o[1] == 1]), spare)
            # Refuse the call with SDCC's signed int return. The actual
            # caller still owns the reserved payload and must release it.
            z.de = (-ENOSPC) & 65535
            z.pc = z.rd16(z.sp)
            z.sp += 2
        else:
            self.assertEqual(len(self.live(z, 1)), spare)
            # Mark the child's remaining descriptors live temporarily.
            at = self.view_base(z, 1)
            for slot in range(spare, VIEW_MAX):
                z.phys[at + slot * VIEW_SIZE] = 1
        self.run_to(z, ("p_idle", "p_return"))
        self.assertEqual((z.pc, z.f & 1, z.a), (self.sym("p_return"), 1, error))
        self.assertEqual(self.everything(z, False), before)
        self.assertEqual(self.live(z, 1), {})
        self.assertEqual(self.field(z, 1, 253, 2), bytes(2))

    def test_object_table_exhaustion_at_every_segment_rolls_back(self):
        for spare in range(6):
            with self.subTest(spare=spare):
                z = self.boot()
                for _ in range(XMEM_OBJECTS - 1):  # the fixture's FILE store occupies one
                    self.alloc(z, 1)
                self.fails(z, ALLOC, le16(1) + bytes(2), ENOSPC)
                if spare < 5:
                    self.child_refusal(z, self.fixtures[self.NAME]["data"], "_private_create",
                                       spare, code_of("EXE_EXEC_ERR_NOSPACE"))
                else:
                    self.load(z, self.NAME)
                    self.assertEqual(len([o for o in self.objects(z) if o[1] == 1]), 5)

    def test_view_pool_exhaustion_at_every_code_view_rolls_back(self):
        for spare in range(4):
            with self.subTest(spare=spare):
                z = self.zoned()
                handle = self.alloc(z, PAGE)
                for _ in range(VIEW_MAX):
                    self.prepare(z, handle, 0, 1, 1)
                self.fails(z, PREPARE, self.prepare_block(handle, 0, 1, 1), ENOSPC)
                if spare < 3:
                    self.child_refusal(z, self.fixtures[self.NAME]["data"],
                                       "_kos_xmem_code_view", spare, ENOSPC)
                else:
                    self.load(z, self.NAME)
                    self.assertEqual(len(self.live(z, 1)), 3)
                self.assertEqual(len(self.live(z, 0)), VIEW_MAX)


ENTER, LEAVE = 0x03, 0x04             # RST 28h: EXEC ENTER / LEAVE
FRAME_SIZE = 22                       # event_common.asm EVENT_FRAME_SIZE,


class TestExecBoundaries(LoaderCase):
    """CODE activations across the kernel's boundaries (spec A6): an
    event delivered over a live activation and a DATA view, the handler's
    own views and its refused ENTER/LEAVE, EXEC and exit with activations
    live in parent and child, stale cookies after pid reuse, rollback.
    The RT clock ticks densely through every test."""

    def boot(self):
        z = super().boot()
        z.rt_hz = 40000
        return z

    def acts(self, z, pid=None):
        at = self.view_base(z, pid) + VIEW_SIZE * VIEW_MAX
        return bytes(z.phys[at:at+48])

    def live_acts(self, z, pid):
        pool = self.acts(z, pid)
        return [pool[i:i+3] for i in range(0, 48, 3) if pool[i] & 7]

    def enter(self, z, view):
        carry, a, cookie = self.vector(z, ENTER, view)
        self.assertEqual(carry, 0, "ENTER refused: %02Xh" % a)
        self.assertTrue(cookie & 0x80)
        return cookie

    def leave(self, z, cookie):
        self.assertEqual(self.vector(z, LEAVE, cookie)[::2], (0, 0))

    def code_pages(self, z, view, width):
        return tuple(self.record(z, view)[6:6 + width])

    def test_timer_switch_with_code_data_and_active_handler(self):
        z = self.boot()
        pid = self.load(z, "zones.exe")
        code = self.seg_info(z, 1)["view"]
        obj = self.alloc(z, PAGE)
        data = self.prepare(z, obj, 0, 3, 1)[0]
        cookie = self.enter(z, code)
        self.shows(z, OPEN, data, (13,))
        self.poke(z, "_process_test_store_size", 0, 0, 0, 0)
        child = TestScheduling.start_job(self, z)[0]
        self.arm_event(z, pid)
        self.take_irq(z)
        self.run_to(z, ("p_event",))
        self.set_regs(z, 41)
        z.pc = self.sym("p_idle")
        names = REGS + ("a", "f", "sp", "pc", "hl")
        def snapshot():
            return (tuple(getattr(z, n) for n in names), self.bank(z), self.acts(z),
                    self.tops(z, pid), self.kbytes(z, "_kos_event_in_handler", 4))
        before = snapshot()
        start = z.nmi_count
        self.assertEqual([TestScheduling.tick(self, z) for _ in range(6)],
                         [pid, pid, child, child, child, pid])
        self.assertEqual(snapshot(), before)
        self.assertGreater(z.nmi_count, start)
        self.event_return(z, ("p_idle",))
        self.leave(z, cookie)

    def test_an_event_over_a_live_activation_and_view(self):
        """The interrupted code runs inside a CODE activation (zone 1)
        with a DATA view open (zone 3).  The handler runs with both still
        shown, in the 22-byte frame; it cannot ENTER or LEAVE, opens a
        view of its own and returns without closing it: EVENT_RETURN
        closes it and the interrupted code gets its exact registers, SP,
        bank, activation and view back, and can LEAVE."""
        z = self.boot()
        pid = self.load(z, "zones.exe")
        code = self.seg_info(z, 1)["view"]
        other = self.seg_info(z, 2)["view"]
        a = self.alloc(z, 0x2000)
        b = self.alloc(z, 0x2000)
        self.write(z, a, 0, 0x1000, pattern(1, 0x40))
        self.write(z, b, 0, 0x1000, pattern(2, 0x40))
        ours = self.prepare(z, a, 0, 3, 1)[0]
        theirs = self.prepare(z, b, 0, 3, 1)[0]
        cookie = self.enter(z, code)
        self.shows(z, OPEN, ours, (13,))
        bank, tops = self.bank(z), self.tops(z, pid)
        self.assertEqual(tops, bytes([cookie, 0, ours, 0]))
        self.assertEqual(hardware(z)[9:12], self.code_pages(z, code, 3))
        self.arm_event(z, pid)
        self.set_regs(z, 9)
        z.a, z.f, z.h, z.l = 0x5A, 0x81, 0x12, 0x34
        regs = {name: getattr(z, name)
                for name in REGS + ("a", "f", "h", "l", "sp")}
        sp = z.sp
        self.take_irq(z)
        self.run_to(z, ("p_event",))
        # The handler: the 22-byte frame, the interrupted map in force.
        self.assertEqual(sp - z.sp, FRAME_SIZE)
        frame = z.sp
        self.assertEqual(self.get(z, frame + 20, 2),
                         le16(self.sym("p_idle")))
        self.assertEqual(self.get(z, frame + 18, 2), bytes([0x81, 0x5A]))
        self.assertEqual(self.get(z, frame + 12, 2), bytes([0x34, 0x12]))
        self.assertEqual(self.bank(z), bank)
        self.assertEqual(self.get(z, 0xA000, 0x40), pattern(1, 0x40))
        self.refused(z, ENTER, other, EBUSY)
        self.refused(z, ENTER, code, EBUSY)
        self.refused(z, LEAVE, cookie, EBUSY)
        self.refused(z, CLOSE, ours, EINVAL)            # not the handler's
        self.shows(z, OPEN, theirs, (13,))
        self.assertEqual(self.get(z, 0xA000, 0x40), pattern(2, 0x40))
        self.assertEqual(self.acts(z)[(cookie >> 3 & 15) * 3:][:3],
                         bytes([cookie & 7, code, 0]))
        self.assertEqual(z.sp, frame)
        self.assertEqual(self.event_return(z, ("p_event", "p_idle")),
                         self.sym("p_idle"))
        self.assert_preserved(z, regs)
        self.assertEqual((self.bank(z), self.tops(z, pid)), (bank, tops))
        self.assertEqual(self.live(z, pid)[theirs >> 3] & 0xC0, 0)
        self.assertEqual(self.kbytes(z, "_kos_event_in_handler", 1)[0],
                         0)
        self.assertEqual(self.get(z, 0xA000, 0x40), pattern(1, 0x40))
        self.shows(z, CLOSE, ours, (13,))
        self.leave(z, cookie)
        image = self.image(z, pid)
        self.assertEqual(hardware(z)[8:15], tuple(image[:7]))
        self.assertEqual(cached(z), self.image_addr(pid))
        self.assertEqual(self.live_acts(z, pid), [])
        self.assertGreater(z.nmi_count, 10)
        self.assertEqual(self.kword(z, "t_rt_count"), z.nmi_count)

    def test_exec_and_exit_inside_activations(self):
        """A parent inside two activations (both CODE zones) runs a child
        that enters its own and exits inside them: the parent's exact
        bank, tops and records come back, the child's are free, and a
        later child on the same pid cannot LEAVE the dead cookies."""
        z = self.boot()
        parent = self.load(z, "zones.exe")
        first = self.enter(z, self.seg_info(z, 1)["view"])
        second = self.enter(z, self.seg_info(z, 2)["view"])
        nested = self.enter(z, self.seg_info(z, 3)["view"])
        bank, tops = self.bank(z), self.tops(z, parent)
        records = self.live_acts(z, parent)
        self.assertEqual(len(records), 3)
        self.assertEqual(records[2][2], first)          # below: zone 1's
        child = self.load(z, "zones.exe")
        self.assertEqual(self.tops(z, child), bytes(4))
        self.assertEqual(hardware(z)[8:15], tuple(self.image(z, child)[:7]))
        self.refused(z, LEAVE, first, EINVAL)  # no local activation yet
        dead = [self.enter(z, self.seg_info(z, 1)["view"]),
                self.enter(z, self.seg_info(z, 2)["view"])]
        self.assertEqual(dead, [first, second])
        self.assertEqual(self.live_acts(z, parent), records)
        self.exit(z, 0x6161)
        self.assertEqual(z.h << 8 | z.l, 0x6161)
        self.assertEqual(self.running(z), parent)
        self.assertEqual((self.bank(z), self.tops(z, parent)), (bank, tops))
        self.assertEqual(self.live_acts(z, parent), records)
        self.assertEqual(self.live_acts(z, child), [])
        self.assertEqual(mirror(z), hardware(z))
        # The next child on that pid: the old cookies are dead.
        again = self.load(z, "zones.exe")
        self.assertEqual(again, child)
        for cookie in dead:
            with self.subTest(cookie=cookie):
                self.refused(z, LEAVE, cookie, EINVAL)
        self.exit(z, 0)
        self.leave(z, nested)
        self.leave(z, second)
        self.leave(z, first)
        self.assertEqual(hardware(z)[8:15],
                         tuple(self.image(z, parent)[:7]))
        self.assertEqual(cached(z), self.image_addr(parent))

    def test_a_refused_exec_inside_an_activation_changes_nothing(self):
        z = self.boot()
        self.load(z, "zones.exe")
        cookie = self.enter(z, self.seg_info(z, 1)["view"])
        data = self.fixtures["zones.exe"]["data"]
        self.poke(z, "_process_test_cwd_fail", 1)
        self.install(z, data)
        # The identity is the gate's copy of the remapped bank after any
        # syscall; the map itself is compared.
        def kept(z):
            return self.everything(z, False)[:-1] + (self.state(z)[:2],
                                                     self.acts(z))
        before = kept(z)
        self.call(z, EXEC, self.exec_block())
        self.assertEqual((z.f & 1, z.a), (1, ENOSPC))
        self.assertEqual(kept(z), before)
        self.poke(z, "_process_test_cwd_fail", 0)
        self.leave(z, cookie)

    def test_an_nmi_at_every_launch_and_resume_instruction(self):
        """The common launch gate entering the low-stack child (SP to its
        stack_top while the child's mapping is in force) and the resume
        gate restoring the parent's frame: an NMI after each of their
        instructions finds its stub and a RAM stack, returns to the
        interrupted instruction with the mapping it found, and the run
        ends exactly as without it."""
        data = self.fixtures["low-stack.exe"]["data"]
        launch = self.sym("_kos_process_launch")
        trap = self.sym("kos_process_return_trap")
        resume = self.sym("_kos_process_resume")
        resume_end = self.sym("kos_process_resume_end")

        def start(z, phase):
            if phase == "exec":
                self.install(z, data)
                self.put(z, ARGS, self.exec_block())
                z.a = EXEC
                stops, entry = ("p_idle",), launch
            else:
                self.load(z, "low-stack.exe")
                self.put(z, ARGS, le16(0x0707))
                z.a = EXIT
                stops, entry = ("p_return",), resume
            z.h, z.l = ARGS >> 8, ARGS & 0xFF
            z.pc = self.sym("p_call")
            z.iff1 = z.iff2 = True
            reason, _ = z.run(LIMIT, stops=StopSet([entry]),
                              check_first=False)
            self.assertEqual(reason, "stop")
            return [self.sym(n) for n in stops]

        def finish(z, stops):
            reason, _ = z.run(LIMIT, stops=StopSet(stops), check_first=False)
            self.assertEqual(reason, "stop")
            regs = tuple(getattr(z, n) for n in
                         REGS + ("a", "h", "l", "pc", "sp", "iff1"))
            return regs, self.state(z), self.running(z), self.owners(z)

        counts = {}
        for phase, lo, hi in (("exec", launch, trap),
                              ("exit", resume, resume_end)):
            z = super().boot()
            stops = start(z, phase)
            # The gate and the common routines it calls, up to its RET
            # into the child's entry or the launcher's call site.
            self.assertTrue(lo <= z.pc < hi)
            gate = 0
            while z.pc >= 0xE000:
                gate += 1
                z.step()
                self.assertLess(gate, 1000)
            expect = finish(z, stops)
            counts[phase] = gate
            for k in range(gate):
                with self.subTest(phase=phase, step=k):
                    z = super().boot()
                    stops = start(z, phase)
                    for _ in range(k):
                        z.step()
                    at, sp = z.pc, z.sp
                    mapping = (hardware(z), mirror(z))
                    ticks = self.kword(z, "t_rt_count")
                    z.nmi_pending = True
                    z.step()
                    self.assertEqual(z.pc, 0x0066)
                    self.assertEqual(bytes(z.rd(0x66 + i) for i in range(3)),
                                     NMI_STUB)
                    self.assertEqual(z.mapper.translate(z.sp)[0], "sram")
                    self.assertEqual(z.rd(z.sp) | z.rd(z.sp + 1) << 8, at)
                    while not (z.pc == at and z.sp == sp):
                        z.step()
                    self.assertEqual((hardware(z), mirror(z)), mapping)
                    self.assertEqual(self.kword(z, "t_rt_count"), ticks + 1)
                    self.assertEqual(finish(z, stops), expect)
        sys.stderr.write("\nNMI injected at %d launch and %d resume "
                         "instructions\n" % (counts["exec"], counts["exit"]))

    def test_the_low_stack_holds_an_event_and_rt_ticks(self):
        """The 4000h stack (512 bytes, 3E00h-3FFFh): an event delivered
        at the idle loop, its handler making a syscall and returning, the
        RT clock ticking through it.  The lowest SP stays inside the
        reservation with the frame, the gate's and the NMI's pushes, and
        nothing below it changes."""
        z = self.boot()
        pid = self.load(z, "low-stack.exe")
        self.assertEqual(z.sp, 0x3FFE)
        guard = self.get(z, 0x3C00, 0x200)              # below the base
        self.arm_event(z, pid)
        low = [z.sp]

        def hook(z):
            if z.mapper.dat_bank and 0x2000 <= z.sp <= 0x4000:
                low.append(z.sp)
        self.take_irq(z)
        while z.pc != self.sym("p_event"):
            z.step()
            hook(z)
        self.assertEqual(0x3FFE - z.sp, FRAME_SIZE)
        z.a = SEG_INFO
        z.h, z.l = ARGS >> 8, ARGS & 0xFF
        self.put(z, ARGS, bytes([9, 0]) + le16(0x0700))
        z.pc = self.sym("p_call")
        while z.pc != self.sym("p_return"):
            z.step()
            hook(z)
        self.event_return(z, ("p_idle",))
        self.assertEqual(z.sp, 0x3FFE)
        lowest = min(low)
        self.assertGreaterEqual(lowest, 0x3E00)
        self.assertEqual(self.get(z, 0x3C00, 0x200), guard)
        sys.stderr.write("\nlow stack: lowest SP %04Xh, %d bytes used of "
                         "512\n" % (lowest, 0x4000 - lowest))


if __name__ == "__main__":
    unittest.main()
