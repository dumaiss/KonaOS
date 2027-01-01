"""Executable zones on the Zephyr-80 production image.

The ezaccept programs (tests/target/process/ezaccept*.c, ezdyn*.c,
ezlow.c), built by `make `, run from the card at the shell:

* ezaccept: a data zone and two CODE zones with three segments.  Overlay
  code doing file I/O into an open view, two CODE zones shown at once
  across nested calls with 8/16/32-bit arguments, A -> B -> A on one zone,
  writes lost in a closed zone, which has no memory, views of a 96 KiB object past
  64 KiB (unaligned, tail, replace) read by overlay code, reads that
  run past a view's end into a closed zone and are refused, a child exec from overlay code, refusals, and
  timer events during veneer calls whose handler leaves a view open.
  Exit gives back every page, view and activation.
* ezaccept deep: 17 nested veneer calls; the fatal exit (KOS_EFAULT) runs
  no target and leaves no activation, view or page behind.
* ezdyn: a data-only CODE segment (DATASEGS= naming a CODE zone):
  permanent code ENTERs its view, reads its image and zeroed storage,
  writes it, LEAVEs, and reads it back by view and by handle; exit gives
  back every page, view and activation.
* ezlow: the 16/40/8 layout (stack top 4000h, a 40 KiB data zone): a
  view of a 40 KiB object, a card read into it and timer events; the
  replay measures the lowest stack pointer.
* The SDK and every link carry none of the far-window interface
  (the Zephyr-80 one).

The kernel transitions themselves (every instruction under NMI, IRQ and
event delivery, the refusal table, pool exhaustion) are
tests/test_transitions.py and tests/test_processes.py.
"""

import os
import re
import subprocess
import sys
import tarfile
import tempfile
import shutil
import unittest
from tests.required import require

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

from test_programs import (BUDGET, SYSTEM_DIR, ROOT, SDK_NAME,  # noqa: E402
                               SDK_TARBALL, USER, ProgramCase, built,
                               exepack, program)
from z80sim import read_symbols  # noqa: E402

# The card file both programs read: byte i is i & FFh.
EZ_BIN = bytes(i & 0xFF for i in range(0x4000))

EZACCEPT_ROWS = ("missing", "tokens-a", "tokens-b", "tokens-c", "view", "overlay-io",
                 "nested", "zones", "aba", "own", "large", "straddle",
                 "child", "refusals", "events-setup", "events")
EZDYN_ROWS = ("info", "enter", "image", "leave", "write", "leave again",
              "handle")
EZLOW_ROWS = ("layout", "view", "read", "events-setup", "events")

@require(built("ezaccept", "ezlow"),
                     "make builds the ezaccept programs")
class TestExecZones(ProgramCase):
    def pools(self, z):
        views = self.view_address(z)
        return ([z.phys[views + p*256 + 12*i] & 0x87 for p in range(32) for i in range(16)],
                [z.phys[views + p*256 + 192 + 3*i] & 7 for p in range(32) for i in range(16)])

    def test_the_zone_layout(self):
        header = exepack.parse_header(program("ezaccept"))
        self.assertEqual(header["zones"][:3], (
            exepack.zone_byte(1, 2, exepack.ZONE_USE_DATA),
            exepack.zone_byte(3, 1, exepack.ZONE_USE_CODE),
            exepack.zone_byte(4, 2, exepack.ZONE_USE_CODE)))
        syms = read_symbols(os.path.join(USER, "ezaccept", "ezaccept.map"))
        # ova, ovb at 8000h (zone exa), ovc at 6000h (zone exb); the
        # permanent runs and the BSS stay out of every zone.
        self.assertEqual(syms["s__XSEG1"], 0x8000)
        self.assertEqual(syms["s__XSEG2"], 0x8000)
        self.assertEqual(syms["s__XSEG3"], 0x6000)
        # These two routines inspect and overwrite both empty CODE zones.
        for name in ("_main", "_ez_zone_sum"):
            self.assertFalse(0x2000 <= syms[name] < 0xC000, name)
        for area in ("_CODE", "_DATA"):
            lo = syms["s_" + area]
            hi = lo + syms["l_" + area]
            self.assertFalse(lo < 0xC000 and hi > 0x2000, (area, lo, hi))

    def run_accept(self, z, suffix=""):
        """Observe both the local launcher status and the fixture's SERIAL output."""
        at = len(z.sio_tx)
        fresh = self.run_line(z, "/fs/ezaccept.exe" + suffix, limit=BUDGET)
        return fresh + bytes(z.sio_tx[at:]).decode("ascii")

    def test_ezaccept_every_case(self):
        z = self.boot({"EZACCEPT.EXE": program("ezaccept"),
                       "EZ.BIN": EZ_BIN})
        self.idle(z)
        free = self.free_pages(z)
        before = self.pools(z)
        fresh = self.run_accept(z)
        self.assertNotIn("FAIL", fresh)
        for row in EZACCEPT_ROWS:
            self.assertIn("ezaccept: %s OK" % row, fresh, row)
        self.assertIn("ezaccept: child", fresh)
        self.assertIn("ezaccept: PASS", fresh)
        self.assertEqual(self.status(fresh), 0, fresh)
        self.assertEqual(self.free_pages(z), free)
        self.assertEqual(self.pools(z), before)

    def test_a_veneer_past_the_frame_stack_is_the_fatal_exit(self):
        z = self.boot({"EZACCEPT.EXE": program("ezaccept"),
                       "EZ.BIN": EZ_BIN})
        self.idle(z)
        free = self.free_pages(z)
        before = self.pools(z)
        fresh = self.run_accept(z, " deep")
        self.assertNotIn("deep returned", fresh)
        self.assertEqual(self.status(fresh), 12, fresh)   # KOS_EFAULT
        self.assertEqual(self.free_pages(z), free)
        self.assertEqual(self.pools(z), before)
        # The shell runs on.
        self.assertIn("ezaccept: PASS",
                      self.run_accept(z))

    @require(built("ezdyn"), "make builds ezdyn")
    def test_a_data_only_segment_is_entered_by_permanent_code(self):
        header = exepack.parse_header(program("ezdyn"))
        self.assertEqual(header["zones"][0],
                         exepack.zone_byte(4, 2, exepack.ZONE_USE_CODE))
        z = self.boot({"EZDYN.EXE": program("ezdyn")})
        self.idle(z)
        free = self.free_pages(z)
        before = self.pools(z)
        out = self.run_line(z, "/fs/ezdyn.exe", limit=BUDGET)
        self.assertNotIn("FAIL", out)
        for row in EZDYN_ROWS:
            self.assertIn("ezdyn: %s OK" % row, out, row)
        self.assertIn("ezdyn: PASS", out)
        self.assertEqual(self.status(out), 0, out)
        self.assertEqual(self.free_pages(z), free)
        self.assertEqual(self.pools(z), before)

    def test_running_into_a_closed_zone_ends_the_program(self):
        """FFh is RST 38h, whatever the stack and the interrupts are. The
        shell and all memory are as before, also after many times."""
        z = self.boot({"wild.exe": program("wild")})
        free = None
        for how in "jsde" * 3:
            fresh = self.run_line(z, "/fs/wild.exe " + how)
            self.assertEqual(self.status(fresh), 12, (how, fresh))
            now = self.kword(z, "_kos_page_free") & 0xff
            self.assertIn(free, (None, now), how)
            free = now
        self.assertEqual(self.status(self.run_line(z, "/fs/wild.exe n")), 3)

    def test_the_low_stack_layout(self):
        data = program("ezlow")
        header = exepack.parse_header(data)
        self.assertEqual(header["stack_top"], 0x4000)
        self.assertEqual(header["zones"][0],
                         exepack.zone_byte(2, 5, exepack.ZONE_USE_DATA))
        z = self.boot({"EZLOW.EXE": data, "EZ.BIN": EZ_BIN})
        self.idle(z)
        serial_start = len(z.sio_tx)
        free, pools = self.free_pages(z), self.pools(z)
        shell = z.mapper.entries[8]
        entry = exepack.LOAD_BASE + header["entry_offset"]
        launch = self.syms["_kos_process_launch"]
        target = self.syms["_kos_proc_entry"]
        stack = self.syms["_kos_proc_stack_top"]
        launches, entries = [], []
        lows = {0x200: 0x200, 0x4000: 0x4000}
        child = None

        def tick(_step):
            nonlocal child
            if not z.mapper.dat_bank and z.pc == launch:
                launches.append((z.rd16(target), z.rd16(stack)))
                self.assertEqual(launches[-1], [(0x1c0, 0x200), (entry, 0x4000)][len(launches)-1])
                self.assertEqual(z.sp, self.syms["kos_gate_stack_top"])
                self.assertFalse(z.iff1)
            mine = z.mapper.entries[8] != shell
            if mine and z.mapper.dat_bank and z.sp < 0x4000:
                # Attribute every low sample to its actual launch, including
                # entry pushes and interrupts before the first user opcode.
                self.assertTrue(launches)
                pc, top = launches[-1]
                if child is None:
                    child = z.mapper.entries[8]
                self.assertEqual(z.mapper.entries[8], child)
                lows[top] = min(lows[top], z.sp)
                if z.pc == pc and len(entries) < len(launches):
                    self.assertEqual((z.sp, z.hl), (top-2, 0x80))
                    entries.append(pc)
            return len(entries) == 2 and not mine

        since = len(z.glyphs)
        z.hid.hid_queue.extend(b"/fs/ezlow.exe\r")
        self.drive(z, BUDGET, tick=tick, every=1,
                   watch={0x0000}, hook=lambda _s: None)
        self.run_to_pattern(z, r"\n/> $", limit=BUDGET, since=since)
        self.assertEqual(self.status(self.trace(z, since)), 0)
        self.idle(z)
        self.assertEqual(self.free_pages(z), free)
        self.assertEqual(self.pools(z), pools)
        fresh = bytes(z.sio_tx[serial_start:]).decode("ascii")
        self.assertNotIn("FAIL", fresh)
        for row in EZLOW_ROWS:
            self.assertIn("ezlow: %s OK" % row, fresh, row)
        self.assertIn("ezlow: PASS", fresh)
        self.assertEqual(launches, [(0x1c0, 0x200), (entry, 0x4000)])
        self.assertEqual(entries, [0x1c0, entry])
        self.assertGreaterEqual(lows[0x200], 0x1d0)
        self.assertLess(lows[0x200], 0x200)
        sys.stderr.write("\nezlow bootstrap: lowest SP %04Xh, %d of 48 bytes\n"
                         % (lows[0x200], 0x200-lows[0x200]))
        used = 0x4000 - lows[0x4000]
        sys.stderr.write("\nezlow stack: lowest SP %04Xh, %d of 512 bytes\n"
                         % (lows[0x4000], used))
        self.assertGreater(used, 0)
        self.assertLess(used, 512)


if __name__ == "__main__":
    unittest.main()
