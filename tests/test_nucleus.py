#!/usr/bin/env python3
"""Boot, IRQ and physical-copy tests for the checked production ROM.

Each movable entry is reached on its linked backing. The reset path is
checked against the plan and emitted ROM bytes before driver installation.
"""

import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from tests.required import require

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(ROOT, "tools"))

import mapcheck  # noqa: E402
import z80sim  # noqa: E402
from z80sim import Ctc, IocCommandPeer, StopSet, V9958Peer, Z80  # noqa: E402

BUILD = os.path.join(ROOT, "build")
IMAGE = os.path.join(BUILD, "konaos.bin")
MAP = os.path.join(BUILD, "konaos.map")
LIMIT = 4000000
# The ROMFS FILE endpoint's row (kernel/ipc/ipc_layout.h) and its request
# codes (abi/kos/protocol.h, abi/kos/fs.h).
IPC_EP_ROMFS = 15
IPC_DIR_IN, IPC_DIR_OUT = 1, 2
KFILE_OP_READ, KFILE_OP_SEEK = 0, 2
KFS_OP_OPEN = 13
KOS_OP_RELEASE = 0xFF
KFS_O_READ = 0x01
KFS_SEEK_SET = 0
BOOT_LIMIT = 40000000

PAGE = 0x2000
SYSTEM_PAGE0, COMMON_PAGE = 0x80, 0xFF
NUCLEUS_PAGES = (0x81, 0x82)
CTL_SYSTEM, CTL_WORKING = 0x02, 0x03
DAT_STATE, DAT_CACHED = 0xEF10, 0xEF21
RT_VECTOR = 0xEF08
ROMFS_FIRST_PAGE = 0x17
CTC2_PORT, CTC2_VECTOR = 0x41, 0x04
IRQ_CTC2 = 2

TRANSCRIPT = (b"KonaOS 1.0.0\r\n"
              b"platform: Zephyr-80\r\n"
              b"kernel entry: OK\r\n"
              b"serial: OK\r\n")


def common(addr):
    return COMMON_PAGE * PAGE | (addr & 0x1FFF)


def nucleus(addr):
    """A nucleus address (logical pages 1-4) as a physical address."""
    return NUCLEUS_PAGES[(addr >> 13) - 1] * PAGE | (addr & 0x1FFF)


def hardware(z):
    m = z.mapper
    return tuple(m.entries) + ((m.map_enable << 1) | m.dat_bank,)


def fixed_entries(z):
    """Return permanent system and common-working entries."""
    state = hardware(z)
    return state[0:3] + state[7:8] + state[15:16]


def mirror(z):
    return tuple(z.phys[common(DAT_STATE):common(DAT_STATE) + 17])


def cached(z):
    return z.phys[common(DAT_CACHED)] | (z.phys[common(DAT_CACHED) + 1] << 8)


@require(os.path.isfile(IMAGE), "make builds the image")
class NucleusCase(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(IMAGE, "rb") as handle:
            cls.rom = handle.read()
        with open(MAP) as handle:
            cls.map_text = handle.read()
        cls.syms = z80sim.read_symbols(MAP)
        cls.plan = json.loads((Path(BUILD) / "placement.json").read_text())
        cls.checked = json.loads((Path(BUILD) / "konaos.checked.json").read_text())
        cls.permanent = (SYSTEM_PAGE0, *NUCLEUS_PAGES, COMMON_PAGE, COMMON_PAGE)

    def machine(self, ctc=False):
        """The board with the production peers the drivers bring up (the
        V9958 and the IOC; the CTC on request)."""
        z = Z80(self.rom, b"")
        z.vdp_peer = V9958Peer()
        z.hid = z.ioc_peer = IocCommandPeer()
        if ctc:
            Ctc().attach(z)
        return z

    def physical(self, address):
        zones = {zone for start, size, zone, role in self.checked["areas"].values()
                 if start <= address < start + size and role == "code"}
        zone, = zones
        backing = self.plan["zones"][zone]
        slot, offset = divmod(address & 0xFFFF, PAGE)
        return backing["pages"][backing["slots"].index(slot)] * PAGE + offset

    def run_to(self, z, name):
        address = self.syms[name]
        pc, physical = address & 0xFFFF, self.physical(address)
        initial = z.tstates
        while z.tstates - initial < BOOT_LIMIT:
            reason, _ = z.run(LIMIT, stops=StopSet([pc]), check_first=False)
            if (reason == "stop" and z.mapper.map_enable and z.mapper.dat_bank == 0 and
                    z.mapper.physical(pc) == physical):
                return
            if reason == "halt":
                break
        self.fail(f"{name} never reached on its linked physical page")

    def boot(self, z):
        """Run to the shell's idle HALT."""
        z.hid.hid_queue.appendleft(0x1b)  # Local startup override.
        reason, _ = z.run(BOOT_LIMIT, halt=True)
        self.assertEqual(reason, "halt")
        return z

    def to_driver_load(self, z):
        """Run to the driver load: the system bank selected, the ROMFS
        reader initialized, no driver loaded yet."""
        self.run_to(z, "_driver_load_all")
        return z

    def call(self, z, name, hl=0, de=0, stack=(), a=None, observe=None):
        """Run one nucleus function from the halted machine: sdcccall(1)
        arguments in HL and DE, the rest on the stack, the return into a
        HALT in the free gate stack.  Returns DE."""
        scratch = self.syms["kos_gate_stack"]
        stop = scratch + 0x170
        z.phys[common(stop)] = 0x76
        words = [stop] + list(stack)
        sp = (0x10000 - 2 * len(words)) & 0xFFFF
        for index, word in enumerate(words):
            at = common(sp + 2 * index)
            z.phys[at] = word & 0xFF
            z.phys[at + 1] = word >> 8
        z.sp = sp
        z.hl, z.de = hl, de
        if a is not None:
            z.a = a
        address = self.syms[name]
        z.pc = address & 0xFFFF
        self.assertEqual(z.mapper.physical(z.pc), self.physical(address), name)
        z.halted = False
        if observe is None:
            reason, _ = z.run(LIMIT, stops=StopSet([stop]), check_first=False)
            self.assertEqual(reason, "stop", "%s did not return" % name)
        else:
            for _ in range(LIMIT):
                if z.pc == stop:
                    break
                flags = (z.iff1, z.iff2)
                z.step()
                observe(flags)
            else:
                self.fail("%s did not return" % name)
        return z.de


class TestBoot(NucleusCase):
    def test_boot_transcript_to_the_shell(self):
        z = self.boot(self.machine())
        self.assertEqual(bytes(z.sio_tx), TRANSCRIPT + b"drivers: ready\r\n")
        # The completed input return is parked on the process page.
        # Hardware idles on the system bank with no active user owner.
        self.assertEqual(hardware(z)[16], CTL_SYSTEM)
        self.assertEqual(z.rd(self.syms["_process_running_pid"]), 255)
        page = z.rd(self.syms["_sr_home"] + 2) * PAGE
        self.assertEqual((z.phys[page+49], z.phys[page+64]), (4, 3))
        self.assertTrue(z.iff1)

    def test_handoff_state(self):
        z = self.machine()
        self.run_to(z, "_kernel_main")
        self.assertEqual(hardware(z), tuple(self.plan["contexts"]["system"]["pages"]) +
                         (CTL_SYSTEM,))
        self.assertEqual(mirror(z), hardware(z))
        self.assertEqual(cached(z), 0)
        self.assertFalse(z.iff1)
        self.assertGreaterEqual(z.sp, 0xE000)

        # Every emitted byte of copied CODE matches its checked ROM backing.
        from tools.ihx import parse_ihx
        linked = parse_ihx((Path(BUILD) / "konaos.ihx").read_text(), top=0x100000)
        for name, (start, size, zone, role) in self.checked["areas"].items():
            if role != "code" or zone == "page0":
                continue
            backing = self.checked["rom_load"][zone]
            for address in range(start, start + size):
                if address not in linked:
                    continue
                slot, offset = divmod(address & 0xFFFF, PAGE)
                index = backing["slots"].index(slot)
                rom = backing["pages"][index] * PAGE + offset
                ram = self.plan["zones"][zone]["pages"][index] * PAGE + offset
                self.assertEqual(z.phys[ram], self.rom[rom], f"{name}:{address:05X}h")
        # The RAM system page-0 image: the low stubs and nothing else.
        page0 = bytearray(0x100)
        entry = self.syms["kos_syscall_entry"]
        page0[0x30:0x33] = bytes([0xC3, entry & 0xFF, entry >> 8])
        page0[0x66:0x69] = bytes([0xC3, RT_VECTOR & 0xFF, RT_VECTOR >> 8])
        base = SYSTEM_PAGE0 * PAGE
        self.assertEqual(bytes(z.phys[base:base + 0x100]), bytes(page0))

    def test_mapping_after_irq_init(self):
        z = self.to_driver_load(self.machine())
        self.assertEqual(mirror(z), hardware(z))
        self.assertTrue(z.iff1)
        self.assertEqual((z.im, z.i), (2, 0xFD))
        self.boot(z)
        self.assertEqual(fixed_entries(z), self.permanent)
        self.assertEqual(mirror(z), hardware(z))

    def test_a_ctc_tick_is_taken_and_counted(self):
        z = self.machine(ctc=True)
        self.run_to(z, "_kernel_boot_drivers")
        # Channel 2 as the timer driver programs it, armed from outside:
        # nothing in this image claims its vector.
        z.ctc.write(0x40, 0x00)
        z.ctc.write(CTC2_PORT, 0xA7)
        z.ctc.write(CTC2_PORT, 0x40)
        # Up to the driver load: the timer driver claims the CTC there.
        self.to_driver_load(z)
        self.assertEqual(bytes(z.sio_tx), TRANSCRIPT)
        delivered = z.ctc.delivered[IRQ_CTC2]
        self.assertGreater(delivered, 0)
        self.assertEqual(fixed_entries(z), self.permanent)
        self.assertEqual(mirror(z), hardware(z))
        out = self.syms["kos_gate_stack"]
        self.call(z, "_irq_diag_counters", hl=out)
        counters = z.phys[common(out):common(out) + 5]
        unexpected = counters[0] | (counters[1] << 8)
        unclaimed = counters[2] | (counters[3] << 8)
        self.assertEqual(unexpected + unclaimed, delivered)


class TestIrqRegistry(NucleusCase):
    def test_claim_refuse_release_and_reclaim_restore_iff(self):
        # irq.lst: sdcccall(1) source in A, handler in DE, context
        # at 4(ix), immediately above the return address.
        for flag in (False, True):
            with self.subTest(iff=flag):
                z = self.to_driver_load(self.machine())
                out = self.syms["kos_gate_stack"]
                handler = self.syms["_irq_diag_counters"]

                def invoke(name, source, target=handler, context=out):
                    z.iff1 = z.iff2 = flag
                    result = self.call(z, name, a=source, de=target,
                                       stack=(context,))
                    self.assertEqual((z.iff1, z.iff2), (flag, flag))
                    return result

                for source, target in ((7, handler), (0, 0), (0, 0x1FFF),
                                       (0, self.syms["_irq_kernel_code_end"])):
                    self.assertEqual(invoke("_irq_claim", source, target),
                                     0xFFFF)
                self.assertEqual(invoke("_irq_release", 7), 0xFFFF)
                self.assertEqual(invoke("_irq_claim", 0), 0)
                self.assertEqual(invoke("_irq_claim", 0,
                                        self.syms["_irq_release"],
                                        out + 16), 0xFFFE)
                # Dispatch the real snapshot handler: a refused duplicate
                # must preserve both the first handler and its context.
                z.phys[common(out):common(out) + 21] = bytes([0xAA]) * 21
                z.phys[common(self.syms["_irq_active_source"])] = 0
                self.call(z, "_irq_dispatch")
                self.assertEqual(bytes(z.phys[common(out):common(out) + 5]),
                                 bytes(5))
                self.assertEqual(bytes(z.phys[common(out + 16):
                                              common(out + 21)]),
                                 bytes([0xAA]) * 5)
                self.assertEqual(invoke("_irq_release", 0), 0)
                self.assertEqual(invoke("_irq_release", 0), 0xFFFD)
                self.assertEqual(invoke("_irq_claim", 0), 0)
                self.assertEqual(invoke("_irq_release", 0), 0)

    def test_counter_snapshot_is_masked_and_restores_iff(self):
        z = self.to_driver_load(self.machine())
        active = common(self.syms["_irq_active_source"])
        # Actual dispatch creates both counter kinds, including carries.
        for source, count in ((7, 257), (0, 258)):
            z.phys[active] = source
            for _ in range(count):
                self.call(z, "_irq_dispatch")
        out = self.syms["kos_gate_stack"]
        base = common(out)
        for flag in (False, True):
            with self.subTest(iff=flag):
                z.phys[base:base + 5] = bytes([0xAA]) * 5
                previous = bytes(z.phys[base:base + 5])
                written = set()

                def observe(flags):
                    nonlocal previous
                    current = bytes(z.phys[base:base + 5])
                    for index, (old, value) in enumerate(zip(previous, current)):
                        if old != value:
                            self.assertEqual(flags, (False, False))
                            self.assertEqual((z.iff1, z.iff2), (False, False))
                            written.add(index)
                    previous = current

                z.iff1 = z.iff2 = flag
                self.call(z, "_irq_diag_counters", hl=out, observe=observe)
                self.assertEqual(written, set(range(5)))
                self.assertEqual(previous, bytes((1, 1, 2, 1, 0)))
                self.assertEqual((z.iff1, z.iff2), (flag, flag))


class TestRomfs(NucleusCase):
    def lookup(self, z, name):
        scratch = self.syms["kos_gate_stack"]
        text, record = scratch + 0x140, scratch + 0x100
        data = name.encode("ascii") + b"\0"
        z.phys[common(text):common(text) + len(data)] = data
        self.assertEqual(self.call(z, "_kos_romfs_lookup", hl=text,
                                   de=record), 0)
        raw = z.phys[common(record):common(record) + 10]
        offset = int.from_bytes(raw[0:4], "little")
        size = int.from_bytes(raw[4:8], "little")
        return record, offset, size

    def file_call(self, z, op, object_=0, de=0, hl=0, buffer=0, word=0):
        """One nucleus call to the ROMFS FILE endpoint (kos_ipc_call with a
        struct kos_ipc_msg in the free gate stack); returns (HL result,
        reply DE)."""
        msg = self.syms["kos_gate_stack"] + 0x110
        at = common(msg)
        z.phys[at:at + 14] = bytes([op, object_]) + b"".join(
            (value & 0xFFFF).to_bytes(2, "little") for value in (de, hl, buffer, word, 0, 0))
        result = self.call(z, "_kos_ipc_call", a=IPC_EP_ROMFS, de=msg)
        return result, int.from_bytes(z.phys[at + 10:at + 12], "little")

    def test_reads_cross_rom_pages_and_match_the_image(self):
        """A READ on the ROMFS FILE endpoint that crosses an 8 KiB ROM page
        of the store returns the image's bytes."""
        z = self.to_driver_load(self.machine())
        _record, offset, size = self.lookup(z, "SHELL.EXE")
        store = ROMFS_FIRST_PAGE * PAGE
        boundary = (offset // PAGE + 1) * PAGE
        at = boundary - offset - 0x80
        self.assertLess(at + 0x100, size)
        scratch = self.syms["kos_gate_stack"]
        buf, seek, name = scratch, scratch + 0x120, scratch + 0x140
        z.phys[common(name):common(name) + 10] = b"shell.exe\0"
        handle, kind = self.file_call(z, KFS_OP_OPEN, de=KFS_O_READ, hl=name)
        self.assertLess(handle, 0x8000, "OPEN refused")
        z.phys[common(seek):common(seek) + 5] = bytes([KFS_SEEK_SET]) + at.to_bytes(4, "little")
        result, position = self.file_call(z, KFILE_OP_SEEK, handle, buffer=seek,
                                          word=(IPC_DIR_IN << 14) | 5)
        self.assertEqual((result, position), (0, at & 0xFFFF))
        result, _ = self.file_call(z, KFILE_OP_READ, handle, buffer=buf,
                                   word=(IPC_DIR_OUT << 14) | 0x100)
        self.assertEqual(result, 0x100)
        logical = offset + at
        self.assertEqual(bytes(z.phys[common(buf):common(buf) + 0x100]),
                         self.rom[store + logical:store + logical + 0x100])
        self.assertEqual(self.file_call(z, KOS_OP_RELEASE, handle)[0], 0)
        # A nucleus call restores every window it mapped.
        self.assertEqual(fixed_entries(z), self.permanent)
        self.assertEqual(mirror(z), hardware(z))

    def test_data_resource_wrappers_preserve_bytes_and_refuse_invalid_imports(self):
        import romfspack
        from replay import splice_store
        payload = bytes(range(64))
        with tempfile.TemporaryDirectory(prefix="resources-") as tmp:
            entries = []
            for name, kind, data in (("resource.bin", "DATA", payload),
                                     ("probe.exe", "EXE", b"EXE fixture"),
                                     ("sio.mod", "MOD", b"MOD fixture")):
                path = os.path.join(tmp, name)
                with open(path, "wb") as handle:
                    handle.write(data)
                entries.append({"name": name, "type": kind, "path": path})
            manifest = os.path.join(tmp, "store.json")
            with open(manifest, "w") as handle:
                json.dump({"files": entries}, handle)
            stream, _ = romfspack.pack(manifest, os.path.join(tmp, "store.romfs"))
        original = self.rom
        try:
            self.rom = splice_store(original, stream)
            z = self.machine()
            self.run_to(z, "_kernel_boot_drivers")
            self.assertEqual(self.call(z, "_kos_romfs_init"), 0)
        finally:
            self.rom = original
        scratch = self.syms["kos_gate_stack"]
        name, out, buf = scratch + 0x140, scratch + 0x120, scratch

        def text(value):
            data = value.encode() + b"\0"
            z.phys[common(name):common(name) + len(data)] = data

        text("RESOURCE.BIN")
        self.assertEqual(self.call(z, "_romfs_resource_size", hl=name, de=out), 0)
        size = int.from_bytes(z.phys[common(out):common(out) + 2], "little")
        self.assertEqual(size, len(payload))
        record, _, lookup_size = self.lookup(z, "resource.bin")
        self.assertEqual(lookup_size, size)
        self.assertEqual(bytes(z.phys[common(record) + 8:common(record) + 10]), b"\x03\x00")
        for offset, count in ((0, 8), (size - 8, 8)):
            self.assertEqual(self.call(z, "_romfs_resource_read", hl=name, de=offset, stack=(buf, count)), count)
            actual = bytes(z.phys[common(buf):common(buf) + count])
            self.assertEqual(actual, payload[offset:offset + count])
        self.assertEqual(self.call(z, "_romfs_resource_read", hl=name, de=size, stack=(buf, 1)), 0xFFFE)
        self.assertEqual(self.call(z, "_romfs_resource_read", hl=name, stack=(0, 1)), 0xFFFE)
        for value, error in (("probe.exe", 0xFFFE), ("sio.mod", 0xFFFE), ("absent.bin", 0xFFFB)):
            text(value)
            self.assertEqual(self.call(z, "_romfs_resource_size", hl=name, de=out), error, value)

    def test_rom_access_copy_reads_a_store_page(self):
        z = self.to_driver_load(self.machine())
        req = self.syms["kos_gate_stack"] + 0x100
        page, offset, length = ROMFS_FIRST_PAGE + 1, 0x1F90, 0x70
        z.phys[common(req):common(req) + 5] = bytes(
            [page, offset & 0xFF, offset >> 8, length, 0])
        z.a = 0xFF
        requests = []
        def observe(_flags):
            if z.pc == self.syms["_kos_page_copy"]:
                requests.append(bytes(z.rd(z.hl+i) for i in range(9)))
        self.call(z, "_rom_access_copy", hl=req, observe=observe)
        destination = self.syms["_rom_access_staging"]
        self.assertEqual(requests, [bytes([4, page, 0, offset & 255,
                         offset >> 8, destination & 255, destination >> 8,
                         length, 0])])
        self.assertEqual(z.a, 0)
        staging = nucleus(self.syms["_rom_access_staging"])
        self.assertEqual(bytes(z.phys[staging:staging + length]),
                         self.rom[page * PAGE + offset:
                                  page * PAGE + offset + length])


class TestPageCopy(NucleusCase):
    """The real linked kos_page_copy, called from the halted machine at the
    driver load (system bank selected), with the request in common memory."""

    LENGTHS = (1, 15, 16, 17, 511, 512, 513, 8192)
    SRC_PAGE, DST_PAGE, ROM_PAGE = 0xE0, 0xE2, ROMFS_FIRST_PAGE
    DIRECT = 0x6000              # active system CODE/DATA aperture
    ZEROES, DIRECT_KIND = "zero", "direct"
    CANARY = 0xA5

    def machine_at_driver_load(self):
        return self.to_driver_load(self.machine())

    def request(self, z, src_page, dst_page, src, dst, length):
        req = self.syms["kos_gate_stack"] + 0x100
        flags = (2 if src_page == self.ZEROES else
                 1 if src_page == self.DIRECT_KIND else 0)
        flags |= 4 if dst_page == self.DIRECT_KIND else 0
        src_page = 0 if isinstance(src_page, str) else src_page
        dst_page = 0 if isinstance(dst_page, str) else dst_page
        z.phys[common(req):common(req) + 9] = bytes(
            [flags, src_page, dst_page, src & 0xFF, src >> 8, dst & 0xFF,
             dst >> 8, length & 0xFF, length >> 8])
        return req

    def place(self, z, page, offset, data):
        base = page * PAGE + offset
        z.phys[base:base + len(data)] = data

    def fetch(self, z, page, offset, length):
        base = page * PAGE + offset
        return bytes(z.phys[base:base + length])

    def run_copy(self, z, src_page, dst_page, src, dst, length):
        fixed = fixed_entries(z)
        self.call(z, "_kos_page_copy",
                  hl=self.request(z, src_page, dst_page, src, dst, length))
        self.assertEqual(fixed_entries(z), fixed)
        self.assertEqual(mirror(z), hardware(z))

    def test_page_to_page_lengths_with_canaries(self):
        z = self.machine_at_driver_load()
        for length in self.LENGTHS:
            data = bytes((i * 7 + length) & 0xFF for i in range(length))
            src_off = 0 if length == 8192 else 0x0123 % (0x2000 - length)
            dst_off = 0 if length == 8192 else 0x0FFF % (0x2000 - length)
            with self.subTest(length=length):
                self.place(z, self.SRC_PAGE, 0, bytes([0x11]) * 0x2000)
                self.place(z, self.SRC_PAGE, src_off, data)
                self.place(z, self.DST_PAGE, 0,
                           bytes([self.CANARY]) * 0x2000)
                self.run_copy(z, self.SRC_PAGE, self.DST_PAGE, src_off,
                              dst_off, length)
                want = bytearray([self.CANARY]) * 0x2000
                want[dst_off:dst_off + length] = data
                self.assertEqual(self.fetch(z, self.DST_PAGE, 0, 0x2000),
                                 bytes(want))

    def test_zero_fill_lengths_with_canaries(self):
        z = self.machine_at_driver_load()
        base = z.mapper.physical(self.DIRECT)
        for length in self.LENGTHS:
            off = 0 if length == 8192 else 0x00F1 % (0x2000 - length)
            want = bytearray([0xFF]) * 0x2000
            want[off:off + length] = bytes(length)
            with self.subTest(length=length, target="page"):
                self.place(z, self.DST_PAGE, 0, bytes([0xFF]) * 0x2000)
                self.run_copy(z, self.ZEROES, self.DST_PAGE, 0, off, length)
                self.assertEqual(self.fetch(z, self.DST_PAGE, 0, 0x2000),
                                 bytes(want))
            with self.subTest(length=length, target="direct"):
                z.phys[base:base + 0x2000] = bytes([0xFF]) * 0x2000
                self.run_copy(z, self.ZEROES, self.DIRECT_KIND, 0,
                              self.DIRECT + off, length)
                self.assertEqual(bytes(z.phys[base:base + 0x2000]),
                                 bytes(want))

    def test_direct_and_page_combinations(self):
        z = self.machine_at_driver_load()
        base = z.mapper.physical(self.DIRECT)
        for length in self.LENGTHS:
            data = bytes((i * 5 + 3 * length) & 0xFF for i in range(length))
            at = 0 if length == 8192 else 0x10
            with self.subTest(length=length, kind="direct to page"):
                z.phys[base:base + length] = data
                self.place(z, self.DST_PAGE, 0,
                           bytes([self.CANARY]) * 0x2000)
                self.run_copy(z, self.DIRECT_KIND, self.DST_PAGE,
                              self.DIRECT, at, length)
                want = bytearray([self.CANARY]) * 0x2000
                want[at:at + length] = data
                self.assertEqual(self.fetch(z, self.DST_PAGE, 0, 0x2000),
                                 bytes(want))
            with self.subTest(length=length, kind="page to direct"):
                self.place(z, self.SRC_PAGE, 0, data)
                z.phys[base:base + 0x2000 + 1] = \
                    bytes([self.CANARY]) * 0x2001
                self.run_copy(z, self.SRC_PAGE, self.DIRECT_KIND, 0,
                              self.DIRECT + at, length)
                want = bytearray([self.CANARY]) * 0x2000
                want[at:at + length] = data
                self.assertEqual(bytes(z.phys[base:base + 0x2000]),
                                 bytes(want))
            with self.subTest(length=length, kind="direct to direct"):
                z.phys[base:base + length] = data
                top = base + 0x2000
                z.phys[top:top + length + 1] = \
                    bytes([self.CANARY]) * (length + 1)
                self.run_copy(z, self.DIRECT_KIND, self.DIRECT_KIND,
                              self.DIRECT, self.DIRECT + 0x2000, length)
                self.assertEqual(bytes(z.phys[top:top + length]), data)
                self.assertEqual(z.phys[top + length], self.CANARY)

    def test_rom_source_reaches_page_and_direct(self):
        z = self.machine_at_driver_load()
        for length in (1, 17, 513, 8192):
            want = self.rom[self.ROM_PAGE * PAGE:
                            self.ROM_PAGE * PAGE + length]
            with self.subTest(length=length, kind="page"):
                self.place(z, self.DST_PAGE, 0,
                           bytes([self.CANARY]) * 0x2000)
                self.run_copy(z, self.ROM_PAGE, self.DST_PAGE, 0, 0, length)
                self.assertEqual(self.fetch(z, self.DST_PAGE, 0, length),
                                 want)
                self.assertEqual(
                    self.fetch(z, self.DST_PAGE, length, 0x2000 - length),
                    bytes([self.CANARY]) * (0x2000 - length))
            with self.subTest(length=length, kind="direct"):
                self.run_copy(z, self.ROM_PAGE, self.DIRECT_KIND, 0,
                              self.DIRECT, length)
                base = z.mapper.physical(self.DIRECT)
                self.assertEqual(bytes(z.phys[base:base + length]), want)

    def test_interrupt_flags_survive(self):
        z = self.machine_at_driver_load()
        self.place(z, self.SRC_PAGE, 0, bytes(range(256)) * 2)
        for flag in (False, True):
            z.iff1 = z.iff2 = flag
            self.run_copy(z, self.SRC_PAGE, self.DST_PAGE, 0, 0, 512)
            self.assertEqual((z.iff1, z.iff2), (flag, flag))


class TestLinkedReservations(NucleusCase):
    def test_geometry_matches_the_checked_reservations(self):
        areas, symbols = mapcheck.parse_map(self.map_text)
        constants = self.plan["constants"]
        mapcheck.check_reservations(areas, symbols, constants, constants)
        mapcheck.check_table_sizes(symbols, ROOT)
        self.assertEqual(self.checked["reservations"]["stacks"]["driver_stack"],
                         [symbols["kos_driver_stack"], symbols["kos_driver_stack_top"]])
        self.assertEqual(self.plan["objects"]["platform_irq"]["place"], "loader")

    def test_missing_copy_stack_is_refused(self):
        areas, symbols = mapcheck.parse_map(self.map_text)
        constants = self.plan["constants"]
        symbols.pop("kos_driver_copy_stack_top")
        with self.assertRaisesRegex(mapcheck.MapError, "kos_driver_copy_stack"):
            mapcheck.check_reservations(areas, symbols, constants, constants)

    def test_wrong_table_size_is_refused(self):
        _, symbols = mapcheck.parse_map(self.map_text)
        symbols["_process_home_end"] += 4
        with self.assertRaisesRegex(mapcheck.MapError, "_process_home"):
            mapcheck.check_table_sizes(symbols, ROOT)
        symbols["_process_home_end"] -= 4
        for old in ("_kos_acts", "_kos_views", "_ipc_chan"):
            with self.assertRaisesRegex(mapcheck.MapError, "obsolete global"):
                mapcheck.check_table_sizes({**symbols, old: 0x4000}, ROOT)
        for new in ("_kos_view_page", "_ipc_refs_page"):
            with self.assertRaisesRegex(mapcheck.MapError, "missing movable"):
                mapcheck.check_table_sizes({k: v for k, v in symbols.items() if k != new}, ROOT)


if __name__ == "__main__":
    unittest.main()
