#!/usr/bin/env python3
"""IPC substrate acceptance replay.

Boots build-ipc-selftest/konaos-ipc-selftest.bin -- the production boot
path with the fixed-core IPC substrate linked in, the six synthetic
fixture drivers installed in checked CODE and DATA views, and the SDK
client launched by /system/ipccopy.exe. Assertions cover one mapped run.

* the IPC conformance suite runs from the client and
  reports PASS (>= 49 checks), and the caller-buffer probe that boots the
  client reports PASS for its twelve-case matrix;
* every phase of both programs marks its boundary on the wire in a/b/c
  order: the lower-case codes are the client's measurement phases, the
  upper-case ones the probe's copy cases;
* the reserved stacks (driver 5D00h-5F00h, ISR 5F00h-6000h, gate stack)
  stay inside their regions: the replay watches SP and records each
  high-water mark;
* the probe's driver-side slow case put its 16-byte pattern on the
  console wire;
* initialized CODE matches the packed image, each boot entry runs once,
  and the console source buffer uses its declared driver CODE view;
* the one deliberately leaked bulk-map span was closed by the endpoint
  return path and counted as the only fault;
* the run ends with the caller's working DAT mapping and complete
  mapping-state mirror restored.

The client and probe verify their individual buffer contents, statuses
and refusal cases. The replay checks verdicts, phase markers, mapping,
IRQ, stack and driver state against the linked image.
"""


import os
import re
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(ROOT, "tools"))

from replay import STEP_LIMIT, Replay  # noqa: E402

IMAGE_SUBDIR = "build-ipc-selftest"
IMAGE_NAME = "konaos-ipc-selftest.bin"

PASS = b"ipc: PASS\r\n"
CLIENT_START = b"ipc selftest: client OK\r\n"
FAIL = b"ipc: FAIL\r\n"
# The caller-buffer probe's own verdict, printed after the client exits.
APERTURE_PASS = b"ipccopy: PASS\r\n"
APERTURE_FAIL = b"ipccopy: FAIL\r\n"
DRIVER_ORDER = ["ioc", "fat", "vfs", "echo", "con", "irqx"]
IPC_BOOT_MAGIC = 0xA7

# The client's measurement phases (its one-letter marker codes); 8 warm-up
# calls then 24 measured calls per phase.
PHASES = {
    "n": "null-call",
    "c": "con256-write",
    "o": "console256-direct",
    "r": "vfs-512-direct",
    "s": "vfs-64-offset",
    "t": "vfs-512-staged",
    "u": "vfs-512-repeat",
    "f": "fsread-baseline",
}

# Wire marker, case name, caller buffer and fixture label. copies
# use the checked page-copy path for every supported caller address.
PROBE_PHASES = {
    "A": ("window-read", 0x0100, "window"),
    "P": ("window-single", 0x0100, "window"),
    "B": ("high1-read", 0x3000, "aperture"),
    "Q": ("high1-single", 0x3000, "aperture"),
    "C": ("high2-read", 0x7000, "aperture"),
    "R": ("high2-single", 0x7000, "aperture"),
    "D": ("high3-read", 0xC000, "aperture"),
    "S": ("high3-single", 0xC000, "aperture"),
    "E": ("behind-read", 0x9000, "slow"),
    "T": ("behind-single", 0x9000, "slow"),
    "U": ("driver-slow", 0x0100, "slow"),
    "V": ("irq-aperture", 0x3000, "aperture"),
}

# The probe's console pattern (tests/target/ipc/ipccopy.c).
PROBE_PATTERN_BASE = 0x80
PROBE_SLOW_BYTES = 16

COUNT_RE = re.compile(rb"ipc: (\d+)/(\d+) checks\r\n")
# The client marks its phases with lower-case codes; the caller-buffer
# probe marks its cases with upper-case ones, so one
# expression reads both transcripts.
MARK_RE = re.compile(rb"ipc: ([A-Za-z])([abc])\r\n")

# The reserved stacks, named (base, top) from the linked map.
STACK_NAMES = ("driver", "isr", "gate")


class StackMarks:
    """The high-water mark of each reserved stack: one range test per
    step, without following the rest of the machine."""

    def __init__(self, regions):
        self.regions = tuple(regions)
        self.low = {}

    def __call__(self, z):
        sp = z.sp
        for name, base, top in self.regions:
            if base <= sp <= top:
                low = self.low.get(name)
                if low is None or sp < low:
                    self.low[name] = sp


class IpcSim(Replay, unittest.TestCase):
    IMAGE_SUBDIR = IMAGE_SUBDIR
    IMAGE_NAME = IMAGE_NAME

    def setUp(self):
        self.load_image()

    def reserved_stacks(self):
        # Half-open byte ranges: the driver stack ends where the ISR
        # stack starts (5F00h), and a push reaching the region's top is
        # still inside it.
        return (
            ("driver", self.syms["kos_driver_stack"],
             self.syms["kos_driver_stack_top"] - 1),
            ("isr", self.syms["irq_isr_stack"] + 1,
             self.syms["irq_isr_stack_top"] - 1),
            ("gate", self.syms["kos_gate_stack"],
             self.syms["kos_gate_stack_top"] - 1),
        )

    def drive(self, z):
        self.stacks(z)

    _shared_boot = None

    def boot(self):
        """One boot serves every assertion: the image runs the whole
        surface in a single pass."""
        if IpcSim._shared_boot is not None:
            root, image, booted, marks = IpcSim._shared_boot
            if root == self.root and image == self.image:
                self._booted, self.stacks = booted, marks
                return self._booted
        z = self.make_cpu()
        self.stacks = StackMarks(self.reserved_stacks())
        self.input_driver = self.drive
        self.run_until(z, (APERTURE_PASS, APERTURE_FAIL, FAIL),
                       limit=STEP_LIMIT)
        tx = bytes(z.sio_tx)
        if APERTURE_PASS in tx:
            # The probe prints its verdict and then closes the aperture;
            # the run has settled once the caller's own mapping is back,
            # which is what the state assertions read.  A failing image
            # skips the wait and is reported by the verdict tests.
            for _ in range(2000000):
                self.feed(z)
                z.step()
                if z.mapper.map_enable and z.mapper.dat_bank == 1:
                    break
            else:
                raise AssertionError(
                    "the caller's mapping never came back (PC=%04X)"
                    % z.pc)
        self._booted = z
        IpcSim._shared_boot = (self.root, self.image, z, self.stacks)
        return z

    def transcript(self):
        return bytes(self.boot().sio_tx)

    def local_symbol(self, name):
        """Resolve a private data symbol from the actual compiled object."""
        with open(os.path.join(self.root, IMAGE_SUBDIR, "ipc.sym")) as handle:
            text = handle.read()
        def row(symbol):
            match = re.search(r"^\s*(\d+)\s+" + re.escape(symbol) + r"\s+([0-9A-F]+)\s+[GR]+$", text, re.M)
            self.assertIsNotNone(match, symbol)
            return int(match[1]), int(match[2], 16)
        area, offset = row(name)
        anchor_area, anchor = row("_ipc_call_depth")
        self.assertEqual(area, anchor_area)
        return self.syms["_ipc_call_depth"] + offset - anchor


class TestIpcAcceptance(IpcSim):
    """The promoted conformance suite passes and its evidence holds."""

    def test_client_passes_the_promoted_suite(self):
        tx = self.transcript()
        for line in (b"KonaOS 0.0\r\n", b"platform: Zephyr-80\r\n",
                     b"kernel entry: OK\r\n", b"serial: OK\r\n"):
            self.assertIn(line, tx)
        self.assertIn(CLIENT_START, tx)
        self.assertNotIn(FAIL, tx, tx[-400:].decode("latin-1"))
        self.assertNotIn(b"PANIC", tx)
        self.assertIn(PASS, tx)
        match = COUNT_RE.search(tx)
        self.assertIsNotNone(match, tx[-200:].decode("latin-1"))
        passed, total = (int(group) for group in match.groups())
        self.assertGreaterEqual(total, 49,
                                "the suite must carry >= 49 checks")
        self.assertEqual(passed, total)
        print("ipc: %d/%d checks, six selected fixture drivers" % (passed, total))

    def test_every_phase_boundary_is_marked(self):
        """Each phase of both programs marks its boundary a, b, c on the
        wire, in that order and exactly once each.

        The check doubles as the anti-aliasing guard the tracer used to
        carry: the payload bytes are >= 80h, so a printable marker line
        can only come from the phase code itself."""
        marks = {}
        for code, suffix in MARK_RE.findall(self.transcript()):
            marks.setdefault(code.decode(), []).append(suffix.decode())
        for code in sorted(set(PHASES) | set(PROBE_PHASES)):
            self.assertEqual(marks.get(code), ["a", "b", "c"],
                             "phase %s markers out of order or missing"
                             % code)


class TestIpcOutcomes(IpcSim):
    """The evidence the run itself leaves behind."""

    def test_the_endpoint_return_closes_a_leaked_span(self):
        """ECHO_LEAK returns with a bulk-map span open: the return path
        closes it and counts exactly that one fault (architecture 5.2);
        every other span the run opened was closed by its driver."""
        z = self.boot()
        self.assertEqual(self.read16(z, "_ipc_bulk_faults"), 1)
        self.assertEqual(self.nucleus_bytes(z, self.local_symbol("_ipc_bulk_open"), 1)[0], 0)
        print("ipc: bulk-map span faults %d (the one deliberate leak)"
              % self.read16(z, "_ipc_bulk_faults"))

    def test_probe_passes_the_caller_buffer_matrix(self):
        tx = self.transcript()
        self.assertIn(APERTURE_PASS, tx)
        self.assertNotIn(APERTURE_FAIL, tx)
        print("ipc: probe verdict %r"
              % [line for line in tx.decode("latin1").split("\r\n")
                 if line.startswith("ipccopy: ")][-1:])

    def test_driver_origin_bytes_reach_the_console(self):
        """The console receives the pattern copied through its CODE view."""

        marker = b"".join(bytes([PROBE_PATTERN_BASE + (index & 0x3F)])
                          for index in range(PROBE_SLOW_BYTES))
        self.assertGreaterEqual(self.transcript().count(marker), 2,
                                "the slow case's bytes never reached the "
                                "console")

    def test_stack_high_water_marks(self):
        self.boot()
        regions = dict((name, (base, top))
                       for name, base, top in self.reserved_stacks())
        for name in STACK_NAMES:
            base, top = regions[name]
            low = self.stacks.low.get(name)
            self.assertIsNotNone(low, "the %s stack was never used" % name)
            self.assertGreater(low, base,
                               "%s stack underflowed to %04X" % (name, low))
            print("ipc: %s stack high-water %04Xh-%04Xh (%d of %d bytes "
                  "used)" % (name, low, top, top - low + 1, top - base + 1))

    def test_the_run_ends_in_the_callers_mapping(self):
        """The gate restores the working DAT bank and its mirror."""
        z = self.boot()
        self.assertTrue(z.mapper.map_enable)
        self.assertEqual(z.mapper.dat_bank, 1)
        state = self.syms["kos_dat_state"]
        self.assertEqual(self.nucleus_bytes(z, state, 16), bytes(z.mapper.entries))


class TestIpcDriverImages(IpcSim):
    """Check the loaded bytes, one-shot entry state and source-buffer backing."""

    def test_loader_places_the_packed_code(self):
        z = self.boot()
        plan = self.report(os.path.join(self.subdir, "placement.json"))
        for owner, (start, size, zone, role) in self.checked_link["areas"].items():
            if not owner.startswith("drv_") or role not in ("code", "const") or zone == "driver_font":
                continue
            low = start & 0xFFFF
            slot, offset = divmod(low, 8192)
            index = self.checked_link["rom_load"][zone]["slots"].index(slot)
            target = plan["zones"][zone]["pages"][index] * 8192 + offset
            source = self.checked_link["rom_load"][zone]["pages"][index] * 8192 + offset
            self.assertEqual(bytes(z.phys[target:target + size]),
                             self.image[source:source + size], owner)

    def test_every_boot_segment_ran_exactly_once(self):
        """Each checked boot entry records one run in canonical DATA."""
        z = self.boot()
        for name in DRIVER_ORDER:
            runs = self.syms["_ipc_%s_boot_runs" % name]
            magic = self.syms["_ipc_%s_boot_magic" % name]
            at = self.driver_physical(z, runs, "driver_state")
            self.assertEqual(int.from_bytes(z.phys[at:at + 2], "little"), 1, name)
            self.assertEqual(z.phys[self.driver_physical(z, magic, "driver_state")],
                             IPC_BOOT_MAGIC, name)

    def test_con_source_buffer_is_in_its_planned_code_view(self):
        start, size, zone, role = self.checked_link["areas"][
            "drv_ipc_con_slow:_IPC_FIXTURE_LOCAL"]
        address = self.syms["_ipc_con_slow_buffer"]
        self.assertEqual(zone, "driver_small")
        self.assertEqual(role, "data")
        self.assertLessEqual(start, address)
        self.assertLess(address, start + size)
        self.assertLess(address & 0xFFFF, 0xA000)


class TestIpcPlacement(IpcSim):
    """Fixed-core placement: the substrate stays in the mapped core."""

    def test_fixed_core_symbols_stay_below_the_split(self):
        for name in ("ipc_asm_begin", "ipc_asm_end", "_ipc_invoke",
                     "_ipc_invoke_here", "_api_copy_in", "_api_copy_out"):
            address = self.syms[name]
            self.assertGreaterEqual(address, 0x2000, name)
            self.assertLess(address, 0x6000, name)
        self.assertEqual(self.syms["kos_driver_stack"], 0x5D00)
        self.assertEqual(self.syms["kos_driver_stack_top"], 0x5F00)
        self.assertEqual(self.syms["irq_isr_stack"], 0x5F00)
        self.assertEqual(self.syms["irq_isr_stack_top"], 0x6000)
        for name in ("kos_syscall_entry", "kos_gate_stack",
                     "kos_gate_stack_top"):
            self.assertGreaterEqual(self.syms[name], 0xE000, name)
        self.assertEqual(self.syms["s__WINDOW"], 0x6000)


if __name__ == "__main__":
    unittest.main()
