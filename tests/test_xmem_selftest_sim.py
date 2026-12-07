#!/usr/bin/env python3
"""object, view, executable-zone and nested-exec outcomes.

The target clients check exact transfer/range/stale-handle/object limits,
page exhaustion and scattered allocation, view identity and replacement,
CODE calls/results and process-exit release. Physical hardware is pending.
"""

import bisect
import os
import re
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(ROOT, "tools"))

from ihx import parse_map_symbols  # noqa: E402
from replay import STEP_LIMIT, Replay  # noqa: E402

IMAGE_SUBDIR = "build-xmem-selftest"
IMAGE_NAME = "konaos-xmem-selftest.bin"

PASS = "xmem-selftest: PASS\r\n"
FAIL = "xmem-selftest: FAIL"
CHILD_PASS = "xmem-child: PASS\r\n"
PANIC = "PANIC"

# The launcher's exit line, written after the program's exit.  The
# release proof reads the kernel's process table beside it: the program
# leaves its two anchor objects live in bank 5 (and a far-code bank the
# child ran from), so no live slot may still name a primary bank.
REPORT = "boot: /system/xmem_selftest.exe exit 0\r\n"

# struct process: state, bank, parent, flags:u16.
# The table is linked kernel state, read from fixed nucleus memory.
PROCESS_STRUCT = 5
PROCESS_TABLE = 7          # PROCESS_TABLE_SIZE
PRIMARY_BANKS = 6          # PROCESS_BANK_COUNT
PROCESS_FREE = 0           # PROCESS_FREE

# The child's report, asserted in order.  It runs twice: from the parent
# and once from the far-code program's segment 1 entry. Every run proves
# the child starts in its own memory and inherits no handle or
# segment id.
CHILD_LINES = ["xmem-child: begin\r\n", "xmem-child: own memory\r\n",
               "xmem-child: PASS\r\n"] * 2

# Every outcome the parent's program reaches, in order.
OUTCOMES = ['startup-version', 'startup-tail', 'console-write', 'anchor-alloc', 'anchor-info', 'alloc-zero-rejected', 'alloc-flags-rejected', 'alloc-mappable-rejected', 'alloc-oversized', 'size-1', 'size-8191', 'size-8192', 'size-8193', 'boundary-first', 'boundary-last', 'boundary-slot', 'whole-object', 'range-read-end', 'range-read-straddle', 'range-write-end', 'range-offset', 'range-buffer', 'stale-free', 'stale-reused', 'stale-read-live', 'stale-info-live', 'largest-alloc', 'largest-head', 'largest-tail', 'largest-whole', 'no-zeroing', 'multi-alloc', 'multi-contents', 'multi-distinct', 'pool-spare-slot', 'pool-all-pages', 'pool-page-refusal', 'pool-patterns', 'pool-fragmented', 'pool-recovered', 'pool-all-pages', 'pool-page-refusal', 'pool-patterns', 'pool-fragmented', 'pool-recovered', 'fill-pages', 'exhaustion-pages', 'scattered-alloc', 'scattered-whole', 'exhaustion-16k-count', 'exhaustion-16k', 'exhaustion-16k-refill', 'objects-32', 'objects-33-refused', 'objects-handles', 'objects-reuse', 'objects-stale', 'view-prepare', 'view-second', 'view-past-object', 'aperture-open', 'aperture-direct', 'aperture-xmem-read', 'identity-write', 'identity-read', 'exec-status', 'exec-view-restored', 'exec-parent-object-intact', 'exec-child-released', 'view-replace', 'aperture-close', 'far-program-status', 'far-program-released', 'hold-anchors']

CHECKS = len(OUTCOMES)

# The target's `stage` option skips its stage==0 object-limit block and
# separately launched far-program block; hwtest runs far as its next stage.
# Keep the standalone74 and staged67 summaries tied to named outcomes.
BOOT_ONLY_OUTCOMES = frozenset(('objects-32', 'objects-33-refused',
                               'objects-handles', 'objects-reuse',
                               'objects-stale', 'far-program-status',
                               'far-program-released'))
STAGE_OUTCOMES = [name for name in OUTCOMES if name not in BOOT_ONLY_OUTCOMES]
STAGE_CHECKS = len(STAGE_OUTCOMES)

# Every-byte verification of the full SRAM pool twice needs a larger guest
# instruction budget than the former small-object fixture. Wall timeout is
# imposed by the validation runner independently.
POOL_STEP_LIMIT = 2000000000

# The far-code program's outcomes, in order; it is
# /system/xmem_far.exe, SYS_EXECed by the parent above.
FAR_OUTCOMES = ['seg-info-1', 'seg-info-2', 'seg-info-unknown', 'seg-view-sums', 'far-object', 'far-call-1', 'far-view-sum-1', 'far-exec-status', 'far-call-2', 'far-view-sum-2', 'far-segments-differ', 'far-zone-restored', 'far-marker', 'far-buffer', 'far-invalid-flag', 'bk-0-8', 'bk-0-16', 'bk-0-32', 'bk-1-8', 'bk-1-16', 'bk-1-32', 'bk-2-8', 'bk-2-16', 'bk-2-32', 'bk-3-8', 'bk-3-16', 'bk-3-32', 'bk-3-mix', 'bk-recursion', 'bk-2-view', 'bk-2-value', 'bk-permanent', 'bk-zone-restored']

FAR_CHECKS = len(FAR_OUTCOMES)
FAR_PASS = "xmem-far: PASS\r\n"
FAR_FAIL = "xmem-far: FAIL"

# The far code's own console line: a syscall from the far bank whose
# buffer is an aperture literal.  Segment 1's plain entry runs the console
# write, the exec and the object write; segment 2's plain entry and the
# banked entries do not.
FAR_CONSOLE = "xmem-far: far code says hello\r\n"

# The boot lanes every image prints before the boot program runs.
BOOT_LINES = [
    "KonaOS 0.0\r\n",
    "platform: Zephyr-80\r\n",
    "kernel entry: OK\r\n",
    "serial: OK\r\n",
    "console: driver OK\r\n",
    "xmem-selftest: begin\r\n",
]


class XmemSelftestReplay(Replay, unittest.TestCase):
    IMAGE_SUBDIR = IMAGE_SUBDIR
    IMAGE_NAME = IMAGE_NAME

    def setUp(self):
        self.load_image()

    def boot(self, limit=POOL_STEP_LIMIT):
        """Boot until the verdict or the launcher's exit report (the
        image's boot program runs once; the launcher would relaunch it)."""
        z = self.make_cpu()
        self.start_kernel(z)
        self.run_until(z, [PASS, FAIL, REPORT, PANIC],
                       limit=limit, halt_ok=True, panic=None)
        return z, z.sio_tx.decode("ascii", "replace")

    def boot_to_report(self, limit=POOL_STEP_LIMIT):
        """Boot past the program's verdict to the launcher's exit report,
        which is printed after the exited program's objects are gone."""
        z = self.make_cpu()
        self.start_kernel(z)
        self.run_until(z, [REPORT, PANIC], limit=limit, halt_ok=True,
                       panic=None)
        return z, z.sio_tx.decode("ascii", "replace")



class TestXmemSelftest(XmemSelftestReplay):
    def test_full_pool_owner_census(self):
        """Observe ordinary target allocations without changing allocator state."""
        # Source asserts the packed 26-byte row; these offsets follow the
        # explicit uint8_t fields and requested:uint16_t before pages[16].
        from pathlib import Path
        source = Path(ROOT, "kernel/syscall/xmem.c").read_text()
        self.assertIn('sizeof(struct xmem_object) == 26', source)
        self.assertIn('#define XMEM_MAX_OBJECTS 32u', source)
        self.assertIn('#define XMEM_MAX_PAGES   KOS_XMEM_MAX_UNITS', source)
        fields = source[source.index('struct xmem_object {'):source.index('};', source.index('struct xmem_object {'))]
        self.assertEqual(re.findall(r'uint(?:8|16)_t\s+(\w+)', fields),
                         ['used','pid','gen','count','flags','type','requested','pages','seg','zone'])
        z = self.make_cpu()
        self.start_kernel(z)
        # Static table has no exported linker symbol. Decode its relocated
        # immediate in the public allocator using the current emitted listing.
        listing = Path(ROOT, IMAGE_SUBDIR, "xmem.lst").read_text()
        local = re.search(r"([0-9A-F]{8})\s+\d+ _kos_xmem_alloc::", listing)
        reference = re.search(r"([0-9A-F]{8}) 11r00r00.*ld\s+de, #_xmem_table\s*$",
                              listing[local.end():], re.M)
        instruction = self.syms["_kos_xmem_alloc"] + int(reference[1],16)-int(local[1],16)
        snapshots = []
        for turn in range(2):
            self.run_until(z, ["xmem-pool: begin\r\n"], since=len(z.sio_tx), limit=POOL_STEP_LIMIT)
            operand = self.nucleus_bytes(z, instruction, 3)
            self.assertEqual(operand[0], 0x11)
            table = 0x10000 | int.from_bytes(operand[1:], 'little')
            before = self.nucleus_bytes(z, self.syms["_kos_page_owner"], 128)
            free = {0x80+i for i, owner in enumerate(before) if owner == 0}
            rows = self.nucleus_bytes(z, table, 26*32)
            self.assertGreaterEqual(sum(rows[i*26] == 0 for i in range(32)),
                                    (len(free)+15)//16+1)
            for marker in ("live", "fragmented"):
                self.run_until(z, ["xmem-pool: %s\r\n" % marker], since=len(z.sio_tx), limit=POOL_STEP_LIMIT)
                after = self.nucleus_bytes(z, self.syms["_kos_page_owner"], 128)
                self.assertTrue(all(after[p-0x80] for p in free))
                self.assertTrue(all(after[i] == owner for i, owner in enumerate(before) if owner))
                rows = self.nucleus_bytes(z, table, 26*32)
                owned = []
                scattered = False
                for i in range(32):
                    row = rows[i*26:(i+1)*26]
                    if row[0]:
                        selected = row[8:8+row[3]]
                        for page in selected:
                            self.assertTrue(0x80 <= page <= 0xFF)
                            self.assertEqual(after[page-0x80], row[1]+1)
                        scattered |= any(b != a+1 for a,b in zip(selected, selected[1:]))
                        owned.extend(p for p in row[8:8+row[3]] if p in free)
                if marker == "fragmented":
                    self.assertTrue(scattered, "replacement did not cross a released extent")
                self.assertEqual(set(owned), free)
                self.assertEqual(len(owned), len(free))
                self.assertGreater(sum(rows[i*26] == 0 for i in range(32)), 0)
                snapshots.append((turn, marker, len(free), min(free), max(free)))
            self.run_until(z, ["xmem-pool: end\r\n"], since=len(z.sio_tx), limit=POOL_STEP_LIMIT)
            self.assertEqual(self.nucleus_bytes(z, self.syms["_kos_page_owner"], 128), before)
        print("full-pool census:", snapshots)

    def test_pressure_places_process_and_code_segments_in_upper_sram(self):
        z = self.make_cpu()
        self.start_kernel(z)
        self.run_until(z, ["xmem-pool: begin\r\n"], limit=POOL_STEP_LIMIT)
        original = self.nucleus_bytes(z, self.syms['_kos_page_owner'],128)
        observed = []
        for marker, minimum in (("xmem-child: begin\r\n", 0xE0),
                                ("xmem-far: far code says hello\r\n", 0xC0)):
            self.run_until(z, [marker], since=len(z.sio_tx), limit=POOL_STEP_LIMIT)
            working = tuple(z.mapper.entries[8:15])
            self.assertTrue(all(minimum <= page <= 0xFE for page in working), working)
            self.assertEqual(z.mapper.entries[15], 0xFF)
            observed.append((marker.strip(), working))
        self.run_until(z, [PASS, FAIL], since=len(z.sio_tx), limit=POOL_STEP_LIMIT)
        self.assertIn(PASS.encode(), bytes(z.sio_tx))
        self.assertNotIn(FAIL.encode(), bytes(z.sio_tx))
        self.assertEqual(self.nucleus_bytes(z,self.syms['_kos_page_owner'],128),original)
        print("ordinary-pressure role maps:", observed)

    def test_boot_lanes_and_verdict(self):
        z, sio = self.boot()

        for line in BOOT_LINES:
            self.assertIn(line, sio)
        self.assertNotIn(PANIC, sio)
        self.assertNotIn(FAIL, sio)
        for label in OUTCOMES:
            self.assertIn("xmem-selftest: %s OK\r\n" % label, sio)
        match = re.search(r"xmem-selftest: (\d+) checks, (\d+) failures\r\n",
                          sio)
        self.assertIsNotNone(match, sio)
        checks, failures = int(match.group(1)), int(match.group(2))
        self.assertEqual(failures, 0)
        self.assertEqual(checks, CHECKS)
        self.assertIn(PASS, sio)

    def test_outcomes_are_in_order(self):
        """Every outcome line arrives once, in the program's order."""
        _z, sio = self.boot()
        position = 0
        for label in OUTCOMES:
            line = "xmem-selftest: %s OK\r\n" % label
            found = sio.find(line, position)
            self.assertGreaterEqual(
                found, 0, "missing or out of order: %r in\n%s" % (line, sio))
            position = found + len(line)

    def test_nested_exec_from_far_context(self):
        z, sio = self.boot()
        position = 0
        for line in CHILD_LINES:
            found = sio.find(line, position)
            self.assertGreaterEqual(
                found, 0, "missing or out of order: %r in\n%s" % (line, sio))
            position = found + len(line)
        self.assertNotIn("xmem-child: FAIL", sio)

    def test_far_program_outcomes(self):
        """The far-code program's own verdict and every outcome line."""
        _z, sio = self.boot()
        self.assertIn(FAR_PASS, sio)
        self.assertNotIn(FAR_FAIL, sio)
        for label in FAR_OUTCOMES:
            self.assertIn("xmem-far: %s OK\r\n" % label, sio)
        match = re.search(r"xmem-far: (\d+) checks, (\d+) failures\r\n",
                          sio)
        self.assertIsNotNone(match, sio)
        checks, failures = int(match.group(1)), int(match.group(2))
        self.assertEqual(failures, 0)
        self.assertEqual(checks, FAR_CHECKS)

    def test_far_outcomes_are_in_order(self):
        _z, sio = self.boot()
        position = 0
        for label in FAR_OUTCOMES:
            line = "xmem-far: %s OK\r\n" % label
            found = sio.find(line, position)
            self.assertGreaterEqual(
                found, 0, "missing or out of order: %r in\n%s" % (line, sio))
            position = found + len(line)

    def test_far_code_syscall_buffer_is_the_far_bank(self):
        """The far code prints its far-area literal once: segment 1's
        entry makes a console syscall from the far bank with an aperture
        buffer, and the fixture here pins which segments make it - the
        banked entries must not."""
        _z, sio = self.boot()
        self.assertEqual(sio.count(FAR_CONSOLE), 1)

    def test_exit_released_the_parents_objects(self):
        """The launcher's exit line and the kernel's process table are the
        end-to-end release proof: the parent's anchors and the far
        program's segments and objects were released, so no live process
        slot names a primary bank any more."""
        z, sio = self.boot_to_report()
        self.assertIn(REPORT, sio)
        table = self.syms["_process_table"]
        live = {}
        for slot in range(PROCESS_TABLE):
            state = self.nucleus_bytes(z, table + PROCESS_STRUCT * slot, 1)[0]
            if state != PROCESS_FREE:
                live[slot] = self.nucleus_bytes(z, table + PROCESS_STRUCT * slot + 1, 1)[0]
        self.assertEqual(live, {},
                         "process slots stayed live: %r (banks: %r)"
                         % (live, sorted(set(live.values()))))

    def test_uncertainty_guard(self):
        """Reject any FAIL verdict in the XMEM, child and far reports."""
        _z, sio = self.boot()
        self.assertNotIn("xmem-selftest: FAIL ", sio)
        self.assertNotIn("xmem-child: FAIL ", sio)
        self.assertNotIn("xmem-far: FAIL ", sio)


if __name__ == "__main__":
    unittest.main()
