#!/usr/bin/env python3
"""The channel call (kernel/ipc/ipc_call.asm) in its self-test image.

build-ipc-channel-test/ipc_channel_test.ihx (`make ipc-channel-image`) links
the channel call with the kernel sources it runs on: both gates, page zero,
the comparing writers, the DAT state, the IRQ executive, the trampoline and
its writer keys and the event core, around the fixture
tests/target/ipc_channel/channel_test.asm.  The test loads the records into
SRAM by link page, writes channel and endpoint rows the way bind would,
and runs one ordered scenario in which every call is followed by another:

* register calls to a mapped and an unmapped provider, a 32-byte buffer
  copy (three buffer placements), nested calls in one CODE pair and across
  pairs, and a forwarded buffer, with T-states and DAT entry writes;
* refusals: handle 00h from pid 0, released and rebound rows, foreign,
  stale and out-of-range handles, an absent endpoint, bad buffers
  (E000h-FFFFh included), a busy endpoint, depth 5, copies with a
  forged token, and a copy whose provider stack lies in the window it
  would borrow;
* peer calls from a nucleus body on the gate stack (driver-stack switch,
  low water of both stacks), masked and with IRQs enabled, with the callee
  already mapped and not mapped, and with an IRQ right after the stack
  switch; kos_ipc_nucleus with a prepared slot that names pages nobody
  maps;
* IRQ and NMI at provider entry, in the copy's move, between a writer's
  mirror store and its OUT, and right after the gate's bank select; each
  IRQ handler's own kos_copy_in and kos_ipc_peer are refused with EBUSY.

After every call it checks the working bank, all sixteen mirrors and the
control mirror, SP, IFF, IX, IY, depth, the endpoint busy counts, system
entry 0 (never lent) and the caller's working entries.  The measurements
are written to build-ipc-channel-test/ipc_channel_results.json.
"""

import bisect
import json
import os
import re
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)

from required import require  # noqa: E402
from z80sim import Z80, read_symbols  # noqa: E402

BUILD = os.environ.get("KOS_IPC_CHANNEL_TEST_DIR") or os.path.join(ROOT, "build-ipc-channel-test")
IHX = os.path.join(BUILD, "ipc_channel_test.ihx")
MAP = os.path.join(BUILD, "ipc_channel_test.map")
CORE_SYM = os.path.join(BUILD, "kernel_ipc_ipc_call.sym")
RESULTS = os.path.join(BUILD, "ipc_channel_results.json")

PAGE = 0x2000
# Link page (address >> 13) -> physical page (channel_test.asm header).
LOAD = {0x05: 0x85, 0x00: 0x80, 0x01: 0x81, 0x02: 0x82, 0x07: 0xFF,
        0x0B: 0xBE, 0x0C: 0xBF, 0x13: 0xBC, 0x14: 0xBD, 0x1B: 0x93}
SYSTEM = [0x80, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0xFF]
WORKING = [0x90, 0x91, 0x92, 0x93, 0x94, 0x95, 0x96, 0xFF]
PAIR_A, PAIR_B, DATA5, DATA6 = (0xBE, 0xBF), (0xBC, 0xBD), 0xB6, 0xB7
CHILD = (0xA8, 0xA9)                  # pages kos_ipc_nucleus names, never mapped
DAT_STATE, CONTROL_MIRROR = 0xEF10, 0xEF20
CTL_SYSTEM, CTL_WORKING = 0x02, 0x03
PROCESS_STACK = 0x6000
PROVIDER_DATA = 0xBE00                # channel_test.asm, window 5 (B6h)
CTC2_VECTOR = 0x04

def errno_values():
    """KOS_E* from abi/kos/errno.h, the values the core assembles with."""
    with open(os.path.join(ROOT, "abi", "kos", "errno.h")) as handle:
        return {m.group(1): int(m.group(2), 16) for m in
                re.finditer(r"^#define KOS_(E[A-Z0-9]+)\s+(0x[0-9A-Fa-f]+)", handle.read(), re.M)}


ERRNO = errno_values()
EINVAL, ENODEV, EBUSY, ENOSPC = (ERRNO[k] for k in ("EINVAL", "ENODEV", "EBUSY", "ENOSPC"))
IN, OUT, FWD = 0x4000, 0x8000, 0x2000
FREE = 0xFF
PID, OTHER = 0, 0x40
CHANNELS = 0xa09c + PID * 256
LIMIT = 200000


def load_ihx(path):
    """Byte map of an Intel HEX file, with extended linear addresses."""
    image, upper = {}, 0
    with open(path) as handle:
        for line in handle:
            line = line.strip()
            if not line.startswith(":"):
                continue
            n, addr, kind = int(line[1:3], 16), int(line[3:7], 16), int(line[7:9], 16)
            data = bytes.fromhex(line[9:9 + 2 * n])
            if kind == 0:
                for i, value in enumerate(data):
                    image[upper + addr + i] = value
            elif kind == 4:
                upper = int.from_bytes(data, "big") << 16
    return image


def map_areas(path):
    """Linked areas: name -> (base, size)."""
    areas = {}
    with open(path) as handle:
        text = handle.read()
    for m in re.finditer(r"^(_\w+)\s+([0-9A-F]{8})\s+([0-9A-F]{8})\s+=", text, re.M):
        areas[m[1]] = (int(m[2], 16), int(m[3], 16))
    return areas


def module_areas(path):
    """One module's area sizes from its .sym area table."""
    sizes = {}
    with open(path) as handle:
        text = handle.read()
    for m in re.finditer(r"^\s+\d+\s+(\S+)\s+size\s+([0-9A-F]+)", text, re.M):
        sizes[m[1]] = sizes.get(m[1], 0) + int(m[2], 16)
    return sizes


class Machine:
    """The loaded image, the scenario's call primitives and its records."""

    def __init__(self, broken=None):
        self.syms = read_symbols(MAP)
        self.image = load_ihx(IHX)
        self.z = z = Z80(b"", b"")
        for page in set(LOAD.values()) | set(SYSTEM) | set(WORKING) | {DATA5, DATA6, *CHILD}:
            z.phys[page * PAGE:(page + 1) * PAGE] = bytes(PAGE)
        for addr, value in self.image.items():
            z.phys[self.phys(addr)] = value
        # The process page zero gets the system page's vectors, as exec
        # installs them: RST 20h, RST 30h and the NMI entry.
        for vector in (0x20, 0x30, 0x66):
            for i in range(3):
                z.phys[0x90 * PAGE + vector + i] = z.phys[0x80 * PAGE + vector + i]
        z.mapper.entries[:] = SYSTEM + WORKING
        z.mapper.map_enable, z.mapper.dat_bank = 1, 0
        for i, page in enumerate(SYSTEM + WORKING):
            z.wr(DAT_STATE + i, page)
        z.wr(CONTROL_MIRROR, CTL_SYSTEM)
        self.rows, self.checks = [], []
        order = sorted((self.phys(v), k) for k, v in self.syms.items()
                       if (v >> 13) in LOAD and not k.startswith(("s__", "l__", ".")))
        self.order_at, self.order_name = [a for a, _ in order], [k for _, k in order]
        self.run_to("_irq_arch_init", "ct_stop", sp=0x0000)
        self.wr8("_process_running_pid", PID)
        z.wr(self.syms["sr_home"] + 2, SYSTEM[5])
        source = 2                                   # CTC2, irq_ctc2_stub
        self.wr16(self.syms["_irq_handler_entry"] + 2 * source, self.sym16("ct_irq_handler"))
        self.wr16(self.syms["_irq_handler_context"] + 2 * source, source)
        for i, page in enumerate((*PAIR_A, DATA5, DATA6)):
            z.wr(self.syms["_irq_handler_pages"] + 4 * source + i, page)
        # Endpoint rows: CODE pair, DATA5, DATA6, entry, flags (bit 0 reentrant).
        self.eps = {1: (PAIR_A, 0, "prov_joy", 0), 2: (PAIR_A, DATA5, "prov_snd", 0),
                    3: (PAIR_B, 0, "prov_nest_x", 0), 4: (PAIR_A, 0, "prov_nest_s", 0),
                    5: (PAIR_A, 0, "prov_self", 0), 6: (PAIR_A, 0, "prov_deep", 1),
                    7: (PAIR_B, 0, "prov_fwd", 0), 8: (PAIR_A, DATA5, "prov_forge_outer", 0),
                    9: (PAIR_A, DATA5, "prov_forge", 0), 10: (PAIR_A, DATA5, "prov_fill", 0)}
        for ep, (pair, d5, label, flags) in self.eps.items():
            entry = self.sym16(label)
            self.write(self.syms["ipc_ep"] + 8 * ep, (*pair, d5, 0, entry & 255, entry >> 8, flags, 0))
        # A never-used row: tag = row (generation 0, never issued), owner FFh.
        for row in range(16):
            self.write(CHANNELS + 4 * row, (row, FREE, 0, 0))
        for ep in self.eps:
            self.bind(ep, ep, PID)
        self.bind(14, 1, OTHER)                      # another owner's row
        self.bind(15, 11, PID)                       # endpoint 11: empty row
        if broken:
            broken(self)

    # -- memory ----------------------------------------------------------------
    def phys(self, addr):
        page = addr >> 13
        assert page in LOAD, hex(addr)
        return LOAD[page] * PAGE + (addr & 0x1FFF)

    def sym16(self, name):
        return self.syms[name] & 0xFFFF

    def write(self, addr, data):
        for i, value in enumerate(data):
            self.z.phys[self.phys(addr + i)] = value

    def wr8(self, name, value):
        self.write(self.syms[name], (value,))

    def wr16(self, addr, value):
        self.write(addr, (value & 255, value >> 8))

    def rd8(self, name, offset=0):
        return self.z.phys[self.phys(self.syms[name] + offset)]

    def busy(self):
        return [self.rd8("ipc_ep", 8 * ep + 7) for ep in self.eps]

    def bind(self, row, ep, owner):
        """Bind's channel rule: the next generation, 1-7, owner and endpoint."""
        at = CHANNELS + 4 * row
        gen = (self.z.phys[self.phys(at)] >> 5) % 7 + 1
        self.write(at, ((gen << 5) | row, owner, ep, 0))
        return (gen << 5) | row

    def release(self, row):
        """Release's channel rule: owner FFh, the tag (generation) kept."""
        self.write(CHANNELS + 4 * row + 1, (FREE,))

    def routine(self, pc):
        """The linked label at or below PC's physical address, in its page."""
        pa = self.z.mapper.physical(pc)
        i = bisect.bisect_right(self.order_at, pa) - 1
        return self.order_name[i] if i >= 0 and self.order_at[i] >> 13 == pa >> 13 else "unlinked"

    def check(self, name, ok, detail=None):
        self.checks.append(dict(name=name, ok=bool(ok), detail=detail))

    # -- execution ----------------------------------------------------------------
    def run_to(self, start, stop, sp, hook=None, bank=0):
        """Run from `start` with SP `sp` (a return to `stop` pushed) or, when
        start is None, from the current PC, until PC = stop in `bank`.
        Returns T-states, entry writes, control writes, stack lows,
        system entry 0 values and T-states by routine."""
        z = self.z
        if start is not None:
            z.sp = (sp - 2) & 0xFFFF
            z.wr16(z.sp, self.sym16(stop))
            z.pc = self.sym16(start)
        stop_at, t0 = self.sym16(stop), z.tstates
        stacks = {"gate": (self.syms["kos_gate_stack"], self.syms["kos_gate_stack_top"]),
                  "driver": (self.syms["kos_driver_stack"], self.syms["kos_driver_stack_top"]),
                  "isr": (self.syms["irq_isr_stack"], self.syms["irq_isr_stack_top"]),
                  "irq_transition": (self.syms["irq_transition_stack"], self.syms["irq_transition_stack_top"])}
        low, writes, selects, entry0, prof = {}, 0, 0, set(), {}
        trap = self.sym16("ct_trap")
        for _ in range(LIMIT):
            if z.pc == stop_at and z.mapper.dat_bank == bank:
                break
            assert z.pc != trap or z.mapper.dat_bank, "reached a stubbed path"
            if hook:
                hook(z)
            op, ext = z.rd(z.pc), z.rd((z.pc + 1) & 0xFFFF)
            interrupt = z.nmi_pending or (z.int_pending and z.iff1)
            if not interrupt and op == 0xED and ext & 0xC7 == 0x41:
                if z.bc & 0x8000:
                    selects += 1
                elif (z.bc & 255) < 16:
                    writes += 1
            for name, (lo, hi) in stacks.items():
                if lo < z.sp <= hi:
                    low[name] = min(low.get(name, hi), z.sp)
            if not any(lo < z.sp <= hi for lo, hi in stacks.values()):
                low["caller"] = min(low.get("caller", 0x10000), z.sp)
            entry0.add(z.mapper.entries[0])
            where, before = self.routine(z.pc), z.tstates
            z.step()
            prof[where] = prof.get(where, 0) + z.tstates - before
        else:
            raise AssertionError(("no stop", hex(z.pc)))
        return dict(tstates=z.tstates - t0, dat_writes=writes, control_writes=selects,
                    stack_low={k: hex(v) for k, v in low.items()}, stack_low_raw=low,
                    system_entry0=sorted(entry0), routines=prof)

    def call(self, name, ch, op=0, de=0, hl=0, ix=0x1357, iy=0, enabled=False, hook=None,
             expect=None):
        """One RST 20h from the process, then the post-state checks."""
        z = self.z
        z.mapper.dat_bank = 1
        z.wr(CONTROL_MIRROR, CTL_WORKING)
        z.halted, z.iff1, z.iff2 = False, enabled, enabled
        ch = ch | 0x20 if 0 < ch < 0x20 else ch      # row r with generation 1
        z.a, z.b, z.c, z.de, z.hl, z.ix, z.iy = ch, op, 0x5A, de, hl, ix, iy
        z.pc, z.sp = self.sym16("p_call"), PROCESS_STACK
        before = list(z.mapper.entries)
        row = self.run_to(None, "p_done", 0, hook=hook, bank=1)
        carry = z.f & 1
        status = z.hl - 0x10000 if z.hl & 0x8000 else z.hl
        row.update(name=name, carry=carry, a=z.a, status=status, de=z.de, bc=z.bc,
                   entries_before=[hex(v) for v in before[:8]],
                   entries_after=[hex(v) for v in z.mapper.entries[:8]])
        post = dict(working_bank=z.mapper.dat_bank == 1,
                    mirrors=[z.rd(DAT_STATE + i) for i in range(16)] == list(z.mapper.entries),
                    control_mirror=z.rd(CONTROL_MIRROR) == CTL_WORKING,
                    sp=z.sp == PROCESS_STACK, ix=z.ix == ix, iy=z.iy == iy,
                    iff=(z.iff1, z.iff2) == (enabled, enabled), depth=self.rd8("ipc_depth") == 0,
                    busy=not any(self.busy()), page_zero_not_lent=row["system_entry0"] == [0x80],
                    working_unchanged=list(z.mapper.entries[8:]) == before[8:])
        row["post"] = post
        self.check(name + ":post", all(post.values()), [k for k, v in post.items() if not v])
        if expect is not None:
            got = ("refused", z.a) if carry else ("ok", status)
            self.check(name + ":result", got == expect, dict(got=got, expect=expect))
        self.rows.append(row)
        return row

    def nucleus(self, name, ep, expect, prepared=None, iy=0, enabled=False, windows=None,
                hook=None, start="ct_peer", stop="ct_peer_done"):
        """kos_ipc_peer (or kos_ipc_nucleus with `prepared`) from a nucleus
        body: system bank, SP 16 bytes below the gate stack top, IFF as
        `enabled`, and windows 3-6 set to `windows` (mirror and entry)
        when given."""
        z = self.z
        z.mapper.dat_bank = 0
        z.wr(CONTROL_MIRROR, CTL_SYSTEM)
        z.halted, z.iff1, z.iff2 = False, enabled, enabled
        if windows:
            for i, page in enumerate(windows, 3):
                z.mapper.entries[i] = page
                z.wr(DAT_STATE + i, page)
        before = list(z.mapper.entries)
        body_sp = self.syms["kos_gate_stack_top"] - 16
        z.a, z.b, z.c, z.de, z.hl, z.iy = ep, 0, 0, 0, 0, iy
        z.ix = self.syms["ct_slot_image"] if prepared else 0x1234
        if prepared:
            self.write(self.syms["ct_slot_image"], prepared)
            start, stop = "ct_nucleus", "ct_nucleus_done"
        ix = z.ix
        z.sp, z.pc = body_sp, self.sym16(start)
        row = self.run_to(None, stop, body_sp, hook=hook, bank=0)
        carry = z.f & 1
        low = row.pop("stack_low_raw")
        row.update(windows_before=[hex(v) for v in before[3:7]],
                   windows_after=[hex(v) for v in z.mapper.entries[3:7]])
        row.update(name=name, carry=carry, a=z.a, status=z.hl, de=z.de,
                   gate_stack_used_below_body=body_sp - low.get("gate", body_sp),
                   driver_stack_used=self.syms["kos_driver_stack_top"] - low.get(
                       "driver", self.syms["kos_driver_stack_top"]))
        post = dict(sp=z.sp == body_sp, ix=z.ix == ix, iy=z.iy == iy,
                    iff=(z.iff1, z.iff2) == (enabled, enabled),
                    windows_restored=list(z.mapper.entries) == before,
                    depth=self.rd8("ipc_depth") == 0, busy=not any(self.busy()),
                    prepared_consumed=self.rd8("ipc_prepared") == 0 and self.rd8("ipc_prepared", 1) == 0,
                    mirrors=[z.rd(DAT_STATE + i) for i in range(16)] == list(z.mapper.entries),
                    gate_stack_return_and_endpoint_only=row["gate_stack_used_below_body"] <= 4,
                    page_zero_not_lent=row["system_entry0"] == [0x80])
        if not carry:
            post["ran_on_driver_stack"] = row["driver_stack_used"] > 0
        row["post"] = post
        self.check(name + ":post", all(post.values()), [k for k, v in post.items() if not v])
        got = ("refused", z.a) if carry else ("ok", z.de if expect[1] is not None else None)
        self.check(name + ":result", got == expect, dict(got=got, expect=expect))
        self.rows.append(row)
        return row

    def inject(self, label, kind, page=None):
        """Hook raising an IRQ (CTC2) or NMI when PC reaches `label` (in
        physical page `page` when given), recording whether the mapping, IFF
        and bank are unchanged when PC comes back to it."""
        addr = self.sym16(label) if isinstance(label, str) else label
        page = page if page is not None else self.phys(self.syms[label] if isinstance(label, str)
                                                       else label) >> 13
        state = {}

        def hook(z):
            here = z.pc == addr and z.mapper.physical(addr) >> 13 == page
            if here and "fired" not in state:
                state.update(fired=True, entries=list(z.mapper.entries), sp=z.sp, iff=z.iff1,
                             bank=z.mapper.dat_bank, nmi=z.nmi_count, masked=not z.iff1)
                if kind == "nmi":
                    z.nmi_pending = True
                else:
                    z.assert_int(CTC2_VECTOR)
            elif here and "resumed" not in state and z.sp == state["sp"]:
                state["resumed"] = (list(z.mapper.entries) == state["entries"] and
                                    z.iff1 == state["iff"] and z.mapper.dat_bank == state["bank"])
        return hook, state

    # -- the scenario ----------------------------------------------------------------
    def scenario(self):
        z = self.z
        data5 = DATA5 * PAGE + (PROVIDER_DATA & 0x1FFF)
        figures = {}

        def provider_bytes(n=32):
            return bytes(z.phys[data5:data5 + n])

        # (b) then (a): the first call maps pair A; the repeat finds it mapped.
        figures["b"] = self.call("b.unmapped.joy", 1)
        figures["a"] = self.call("a.mapped.joy", 1)
        self.call("a.mapped.joy.repeat", 1)
        self.check("a.caller_identity_is_pid", figures["a"]["de"] == PID, figures["a"]["de"])
        self.check("a.zero_dat_writes", figures["a"]["dat_writes"] == 0, figures["a"]["dat_writes"])
        self.check("b.maps_code_pair", figures["b"]["dat_writes"] == 2, figures["b"]["dat_writes"])
        # (c) one 32-byte IN buffer: high, in the caller's page zero, across a page.
        for where, addr in (("high", 0xA000), ("page0", 0x0200), ("page_boundary", 0x7FF0)):
            data = bytes(range(0x40 + len(where), 0x60 + len(where)))
            for rep in ("first", "repeat"):
                for i, value in enumerate(data):
                    z.phys[WORKING[(addr + i) >> 13] * PAGE + ((addr + i) & 0x1FFF)] = value
                z.phys[data5:data5 + 32] = bytes(32)
                row = self.call("c.in32.%s.%s" % (where, rep), 2, op=1, ix=addr, iy=IN | 32,
                                expect=("ok", 32))
                figures["c." + where] = row        # DATA5 restored at each user return
                self.check(row["name"] + ":bytes", provider_bytes() == data)
        # An OUT buffer: the provider fills the caller's buffer.
        z.phys[data5:data5 + 32] = bytes(range(0x80, 0xA0))
        self.call("c.out32.high", 10, ix=0xA100, iy=OUT | 32, expect=("ok", 32))
        self.check("c.out32.bytes", bytes(z.phys[0x95 * PAGE + 0x100:0x95 * PAGE + 0x120])
                   == bytes(range(0x80, 0xA0)))
        # The copy refuses while the provider's stack lies in the window it
        # would borrow (prov_snd's PS_STACK_OP variant runs on SP = D000h,
        # window 6, and copies to window-5 memory): nothing moves.
        z.phys[data5:data5 + 32] = bytes(32)
        self.call("c.in32.stack_in_window", 2, op=0x55, ix=0xA000, iy=IN | 32,
                  expect=("ok", -EINVAL))
        self.check("c.in32.stack_in_window:no_bytes", provider_bytes() == bytes(32))
        # (d) nested: same pair, across pairs, a forwarded buffer.
        self.call("a.before_nested", 1)
        figures["d.same"] = row = self.call("d.nested.same_pair", 4)
        self.check("d.callee_sees_84h", row["de"] == 0x84, hex(row["de"]))
        self.call("d.nested.same_pair.repeat", 4)
        figures["d.cross"] = row = self.call("d.nested.cross_pair", 3)
        self.check("d.cross_callee_sees_83h", row["de"] == 0x83, hex(row["de"]))
        self.call("d.nested.cross_pair.repeat", 3)
        for i in range(32):
            z.phys[0x95 * PAGE + i] = i
        z.phys[data5:data5 + 32] = bytes(32)
        figures["d.forward"] = self.call("d.forward_in.32", 7, ix=0xA000, iy=IN | 32, expect=("ok", 32))
        self.check("d.forward:bytes", provider_bytes() == bytes(range(32)))
        self.call("d.forward_in.32.repeat", 7, ix=0xA000, iy=IN | 32, expect=("ok", 32))
        # Refusals, each followed by a good call on the state it left.
        self.bind(11, 1, PID)
        self.release(11)                             # just released: tag kept
        old = self.bind(12, 1, PID)
        self.release(12)
        new = self.bind(12, 1, OTHER)                # rebound by another owner
        refusals = [("handle_00h_pid0", 0x00, {}, EINVAL), ("released_row", 0x2b, {}, EINVAL),
                    ("rebound_old_handle", old, {}, EINVAL),
                    ("rebound_new_handle_other_owner", new, {}, EINVAL),
                    ("absent_endpoint", 0x2F, {}, ENODEV), ("stale_generation", 0x41, {}, EINVAL),
                    ("foreign_owner", 0x2E, {}, EINVAL), ("row_out_of_range", 0x3F, {}, EINVAL),
                    ("buffer_at_E000", 2, dict(ix=0xE000, iy=IN | 16), EINVAL),
                    ("buffer_at_FFF0", 2, dict(ix=0xFFF0, iy=IN | 16), EINVAL),
                    ("buffer_end_past_DFFF", 2, dict(ix=0xDFF0, iy=IN | 32), EINVAL),
                    ("buffer_below_0100", 2, dict(ix=0x00F0, iy=IN | 16), EINVAL),
                    ("length_4097", 2, dict(ix=0x2000, iy=IN | 0x1001), EINVAL),
                    ("no_direction", 2, dict(ix=0xA000, iy=0x0010), EINVAL),
                    ("user_forward_bit", 2, dict(ix=0xA000, iy=IN | FWD | 16), EINVAL)]
        for name, ch, regs, err in refusals:
            row = self.call("refuse." + name, ch, op=1, expect=("refused", err), **regs)
            self.check("refuse." + name + ":no_dat_writes", row["dat_writes"] == 0, row["dat_writes"])
            self.call("refuse." + name + ".next", 1)
        self.call("refuse.busy_endpoint", 5, expect=("ok", -EBUSY))
        self.call("refuse.busy_endpoint.next", 1)
        self.call("refuse.depth_5", 6, de=10, expect=("ok", -ENOSPC))
        self.call("refuse.depth_5.next", 1)
        self.call("nested.depth_4", 6, de=3, expect=("ok", 0))
        # Forged tokens: another endpoint's live request, then a dead one.
        z.phys[data5:data5 + 8] = bytes(8)
        row = self.call("refuse.forged_token_copy", 8, ix=0xA000, iy=IN | 32)
        self.check("refuse.forged_token_copy:other_endpoint_request",
                   row["status"] == -EINVAL, row["status"])
        self.check("refuse.forged_token_copy:dead_request", row["de"] == 0x10000 - EINVAL, hex(row["de"]))
        self.check("refuse.forged_token_copy:no_bytes", provider_bytes(8) == bytes(8))
        self.call("refuse.forged_token_copy.next", 1)
        # Interrupts.  The handler (pair A) is not the provider's pair B.
        cases = [("irq.provider_entry", 3, {}, ("prov_nest_x", "irq", PAIR_B[0])),
                 ("nmi.provider_entry", 3, {}, ("prov_nest_x", "nmi", PAIR_B[0])),
                 ("irq.copy_move", 2, dict(op=1, ix=0xA000, iy=IN | 32), ("ipc_copy_move", "irq", None)),
                 ("nmi.copy_move", 2, dict(op=1, ix=0xA000, iy=IN | 32), ("ipc_copy_move", "nmi", None)),
                 ("irq.pending_out", 2, dict(op=1, ix=0xA000, iy=IN | 32), ("sr_map_data6_out", "irq", None)),
                 ("nmi.pending_out", 2, dict(op=1, ix=0xA000, iy=IN | 32), ("sr_map_data6_out", "nmi", None)),
                 ("irq.after_select", 1, {}, ("kos_call_selected", "irq", None)),
                 ("nmi.after_select", 1, {}, ("kos_call_selected", "nmi", None)),
                 ("irq.none_enabled", 1, {}, None)]
        for name, ch, regs, inj in cases:
            for i in range(32):
                z.phys[0x95 * PAGE + i] = 100 + i
            z.phys[data5:data5 + 32] = bytes(32)
            irq0, nmi0 = self.rd16("ct_irq_count"), self.rd16("ct_nmi_count")
            self.wr8("ct_irq_copy", 0)
            self.wr8("ct_irq_peer", 0)
            hook, st = self.inject(*inj) if inj else (None, {"fired": True})
            row = self.call(name, ch, enabled=True, hook=hook, **regs)
            took = (self.rd16("ct_irq_count") - irq0, self.rd16("ct_nmi_count") - nmi0)
            row["interrupts_taken"] = took
            if inj:
                want = (1, 0) if inj[1] == "irq" else (0, 1)
                self.check(name + ":taken_once", took == want, took)
                if inj[1] == "irq":
                    refused = (self.rd8("ct_irq_copy"), self.rd8("ct_irq_peer"))
                    self.check(name + ":handler_copy_peer_ebusy",
                               refused == (EBUSY, EBUSY), refused)
                masked = st.get("masked")
                # A masked IRQ waits for the provider's EI; the rest resume in place.
                self.check(name + ":resumed_unchanged",
                           st.get("fired") and (st.get("resumed") or (masked and inj[1] == "irq")), st)
            self.check(name + ":result", not row["carry"] and
                       (row["status"] == 32 if regs else 0 <= row["status"] <= 255), row["status"])
            if regs:
                self.check(name + ":bytes", provider_bytes() == bytes(range(100, 132)))
            self.call(name + ".next", 1, enabled=True)
        # Peer calls from a nucleus body on the gate stack.
        self.nucleus("peer.depth0.joy", 1, ("ok", 0x80))
        self.nucleus("peer.depth0.nested", 4, ("ok", 0x84))
        self.nucleus("peer.depth0.absent_index_20", 20, ("refused", ENODEV))
        self.nucleus("peer.depth0.empty_row_11", 11, ("refused", ENODEV))
        # The same from a body with IRQs enabled whose windows 3-6 hold
        # pages no provider uses (83h-86h): every window is restored.
        home = SYSTEM[3:7]
        self.nucleus("peer.depth0.enabled.unmapped_joy", 1, ("ok", 0x80), enabled=True, windows=home)
        self.nucleus("peer.depth0.enabled.unmapped_snd_data5", 2, ("ok", None), enabled=True,
                     windows=home)
        self.nucleus("peer.depth0.enabled.unmapped_pair_b_nested", 3, ("ok", None), enabled=True,
                     windows=home)
        irq0 = self.rd16("ct_irq_count")
        hook, st = self.inject("kos_ipc_peer_switched", "irq")
        name = "peer.depth0.enabled.irq_after_switch"
        row = self.nucleus(name, 1, ("ok", 0x80), enabled=True, windows=home, hook=hook)
        row["interrupts_taken"] = self.rd16("ct_irq_count") - irq0
        self.check(name + ":taken_once", row["interrupts_taken"] == 1, row["interrupts_taken"])
        self.check(name + ":on_driver_stack", st.get("sp") == self.syms["kos_driver_stack_top"],
                   hex(st.get("sp", 0)))
        self.check(name + ":resumed_unchanged", st.get("fired") and st.get("resumed"), st)
        # kos_ipc_nucleus: fill 32 bytes of pages no window shows.
        z.phys[data5:data5 + 32] = bytes(range(0xC0, 0xE0))
        image = (0x00, 0x01, 32, 0, 2, CHILD[0], CHILD[1])       # 0100h, 32 B, OUT
        row = self.nucleus("nucleus.prepared_unmapped", 10, ("ok", None), prepared=image, iy=OUT | 32)
        self.check("nucleus.prepared_unmapped:status", row["status"] == 32, row["status"])
        self.check("nucleus.prepared_unmapped:bytes",
                   bytes(z.phys[CHILD[0] * PAGE + 0x100:CHILD[0] * PAGE + 0x120]) == bytes(range(0xC0, 0xE0)))
        self.check("nucleus.child_pages_never_mapped",
                   not set(CHILD) & set(z.mapper.entries))
        image = (0xF0, 0x1F, 32, 0, 2, CHILD[0], CHILD[1])       # 1FF0h: both pages
        z.phys[data5:data5 + 32] = bytes(range(0x20, 0x40))
        row = self.nucleus("nucleus.prepared_two_pages", 10, ("ok", None), prepared=image, iy=OUT | 32)
        self.check("nucleus.prepared_two_pages:bytes",
                   bytes(z.phys[CHILD[0] * PAGE + 0x1FF0:CHILD[0] * PAGE + 0x2000]) +
                   bytes(z.phys[CHILD[1] * PAGE:CHILD[1] * PAGE + 16]) == bytes(range(0x20, 0x40)))
        self.nucleus("nucleus.length_0", 10, ("refused", EINVAL), prepared=(0, 1, 0, 0, 2, *CHILD))
        self.nucleus("nucleus.no_direction", 10, ("refused", EINVAL), prepared=(0, 1, 32, 0, 0, *CHILD))
        self.nucleus("peer.after_nucleus", 1, ("ok", 0x80))
        self.call("peer.depth0.next", 1)
        return figures

    def rd16(self, name):
        return self.rd8(name) | self.rd8(name, 1) << 8


def placement():
    """Each table inside one 256-byte page; areas inside their zones; the
    RST 20h vector; the channel call's bytes by region."""
    syms, areas = read_symbols(MAP), map_areas(MAP)
    out = dict(tables={}, areas={k: dict(base=hex(b), size=s) for k, (b, s) in areas.items()})
    order = ["ipc_ep", "ipc_desc", "ipc_owner", "ipc_tables_end"]
    for name, end in zip(order, order[1:]):
        lo, hi = syms[name], syms[end] - 1
        out["tables"][name] = dict(base=hex(lo), size=hi - lo + 1, one_page=lo >> 8 == hi >> 8)
    core = module_areas(CORE_SYM)
    out["ipc_call_bytes"] = dict(fixed_code=core.get("_CODE", 0), fixed_tables=core.get("_IPC_TAB", 0),
                                 fixed_cells=core.get("_DATA", 0), common=core.get("_COMMON", 0),
                                 page_zero_vector=core.get("_PAGE_ZE", 0))
    fixed = [k for k in ("_CODE", "_RCONST", "_DATA", "_VIEW_FRAMES", "_IPC_TABLES", "_IRQ_BOOT")]
    out["fixed_in_nucleus"] = all(0x2000 <= areas[k][0] and areas[k][0] + areas[k][1] <= 0x5D00
                                  for k in fixed)
    out["fixed_disjoint"] = all(areas[a][0] + areas[a][1] <= areas[b][0]
                                for a, b in zip(sorted(fixed, key=lambda k: areas[k][0]),
                                                sorted(fixed, key=lambda k: areas[k][0])[1:]))
    common_end = max(areas[k][0] + areas[k][1] for k in ("_COMMON", "_COMMON_DATA"))
    out["common_below_dat_state"] = areas["_COMMON"][0] + areas["_COMMON"][1] <= areas["_COMMON_DATA"][0] \
        and common_end <= 0xEF00
    image = load_ihx(IHX)
    entry = syms["kos_call_entry"]
    out["rst20_vector"] = syms["_kos_rst20_vector"] == 0x20 and \
        bytes(image.get(0x20 + i, 0xFF) for i in range(3)) == bytes((0xC3, entry & 255, entry >> 8))
    return out


def layout_constants():
    """The IPC_* values of kernel/ipc/ipc_layout.h, the one source of the
    channel-call layouts both the C side and the core use."""
    with open(os.path.join(ROOT, "kernel", "ipc", "ipc_layout.h")) as handle:
        return {m[1]: int(m[2], 0) for m in
                re.finditer(r"^#define (IPC_\w+)\s+(0x[0-9A-Fa-f]+|\d+)u?\s*$", handle.read(), re.M)}


def assembler_equates(path):
    with open(path) as handle:
        return {m[1]: int(m[2], 0) for m in
                re.finditer(r"^(IPC_\w+)\s*=\s*(0x[0-9A-Fa-f]+|\d+)\b", handle.read(), re.M)}


class TestSharedLayout(unittest.TestCase):
    def test_the_layouts_have_one_source(self):
        layout = layout_constants()
        for name in ("IPC_CH_ROWS", "IPC_CH_FREE", "IPC_CH_ROW_MASK", "IPC_CH_ENDPOINT_MASK",
                     "IPC_EP_ROWS", "IPC_EP_ROMFS", "IPC_DIR_IN", "IPC_DIR_OUT", "IPC_DIR_INOUT",
                     "IPC_BUF_MAX", "IPC_CALLER_PROVIDER", "IPC_MSG_REPLY_BC"):
            self.assertIn(name, layout)
        # Neither the core nor its include, nor the C header, restates them.
        for path in (("kernel", "ipc", "ipc_call.inc"), ("kernel", "ipc", "ipc_call.asm")):
            self.assertEqual(set(assembler_equates(os.path.join(ROOT, *path))) & set(layout), set(),
                             path)
        with open(os.path.join(ROOT, "kernel", "ipc", "ipc_core.h")) as handle:
            core_h = handle.read()
        self.assertEqual(set(re.findall(r"^#define (IPC_\w+)\s", core_h, re.M)) & set(layout), set())
        self.assertIn('#include "kernel/ipc/ipc_layout.h"', core_h)

    @require(os.path.exists(os.path.join(BUILD, "kos_abi.inc")),
             "build the image first: make ipc-channel-image")
    def test_the_generated_equates_match_the_source(self):
        self.assertEqual(assembler_equates(os.path.join(BUILD, "kos_abi.inc")), layout_constants())

    def test_row_and_message_field_order(self):
        layout = layout_constants()
        # struct ipc_chan_row, struct ipc_ep_row, struct ipc_slot_image and
        # struct kos_ipc_msg field order (kernel/ipc/ipc_core.h checks the C
        # structures against these at compile time).
        self.assertEqual([layout[f"IPC_CH_{f}"] for f in ("TAG", "OWNER", "ENDPOINT", "OBJECT", "SIZE")],
                         [0, 1, 2, 3, 4])
        self.assertEqual([layout[f"IPC_EP_{f}"] for f in
                          ("CODE3", "CODE4", "DATA5", "DATA6", "ENTRY", "FLAGS", "BUSY", "SIZE")],
                         [0, 1, 2, 3, 4, 6, 7, 8])
        self.assertEqual([layout[f"IPC_SLOT_{f}"] for f in ("ADDR", "LENGTH", "DIR", "PAGE0", "PAGE1", "IMAGE")],
                         [0, 2, 4, 5, 6, 7])
        self.assertEqual([layout[f"IPC_MSG_{f}"] for f in
                          ("OP", "OBJECT", "DE", "HL", "BUFFER", "WORD", "REPLY_DE", "REPLY_BC", "SIZE")],
                         [0, 1, 2, 4, 6, 8, 10, 12, 14])
        self.assertLess(layout["IPC_EP_ROMFS"], layout["IPC_EP_ROWS"])


@require(os.path.exists(IHX), "build the image first: make ipc-channel-image")
class TestIpcChannel(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.m = Machine()
        cls.figures = cls.m.scenario()
        cls.place = placement()
        with open(RESULTS, "w") as handle:
            json.dump(dict(format="ipc-channel-selftest/1", placement=cls.place,
                           checks=cls.m.checks, rows=[{k: v for k, v in r.items() if k != "stack_low_raw"}
                                                      for r in cls.m.rows]),
                      handle, indent=1, sort_keys=True, default=str)

    def failed(self, prefix):
        return [c for c in self.m.checks if c["name"].startswith(prefix) and not c["ok"]]

    def test_every_call_leaves_the_exact_state(self):
        self.assertEqual([c for c in self.m.checks if c["name"].endswith(":post") and not c["ok"]], [])

    def test_register_calls_and_transfers(self):
        self.assertEqual(self.failed("a.") + self.failed("b.") + self.failed("c.") + self.failed("d."), [])
        self.assertEqual(self.figures["c.high"]["dat_writes"], 4)
        self.assertEqual(self.figures["c.page0"]["dat_writes"], 4)
        self.assertEqual(self.figures["c.page_boundary"]["dat_writes"], 6)

    def test_refusals_and_forged_tokens(self):
        self.assertEqual(self.failed("refuse."), [])
        self.assertTrue(any(c["name"] == "refuse.forged_token_copy:dead_request" for c in self.m.checks))

    def test_nested_depth_and_nucleus_peers(self):
        self.assertEqual(self.failed("nested.") + self.failed("peer.") + self.failed("nucleus."), [])

    def test_interrupt_interleavings(self):
        self.assertEqual(self.failed("irq.") + self.failed("nmi."), [])

    def test_token_borrow_window_and_lifetime(self):
        m = Machine()
        z = m.z
        layout = layout_constants()
        sp = m.sym16("kos_driver_stack_top")
        run = sp - 32
        endpoint = m.syms["ipc_ep"] + 2 * layout["IPC_EP_SIZE"]
        m.wr8("ipc_depth", 1)
        m.write(m.syms["ipc_owner"], (2, 3))
        # A captured span straddles caller pages 90h and 91h at 1FF0h.
        m.write(m.syms["ipc_desc"], (0xF0, 0x1F, 64, 0, 3, 0x90, 0x91))
        z.phys[0x90 * PAGE + 0x1FF0] = 0x81
        z.phys[0x91 * PAGE] = 0x42

        def borrow(expected, *, token=0, offset=0, length=64, direction=3, hook=None):
            z.hl, z.de = token, offset
            z.ix, z.iy = 0x1357, 0x2468
            z.wr16(sp - 5, length)
            z.wr(sp - 3, direction)
            z.wr16(sp - 2, run)
            z.wr16(run, 0xFFFF)
            iff = (z.iff1, z.iff2)
            m.run_to("_kos_borrow", "ct_stop", sp - 5, hook)
            self.assertEqual((z.de, z.rd16(run)), expected)
            self.assertEqual((z.sp, z.ix, z.iy, (z.iff1, z.iff2)),
                             (sp, 0x1357, 0x2468, iff))

        def mapping(window, page, recorded):
            expected = SYSTEM + WORKING
            expected[window] = page
            self.assertEqual(list(z.mapper.entries), expected)
            self.assertEqual([z.rd(DAT_STATE + i) for i in range(16)], expected)
            self.assertEqual(m.rd8("_ipc_borrow_window"), recorded)

        refused = (0, 0xFFFF)
        for args in (dict(token=0x2000), dict(offset=64), dict(offset=0xFFFF),
                     dict(length=0), dict(direction=0), dict(direction=4)):
            with self.subTest(args=args):
                borrow(refused, **args)
                mapping(6, SYSTEM[6], 0)
        for guard in ("_ipc_irq_active",):
            m.wr8(guard, 1)
            borrow(refused)
            m.wr8(guard, 0)
            mapping(6, SYSTEM[6], 0)
        m.wr8("ipc_depth", 2)
        borrow(refused)                  # slot zero belongs to endpoint 2
        mapping(6, SYSTEM[6], 0)
        m.wr8("ipc_depth", 1)
        m.write(m.syms["ipc_owner"], (2, 2))

        z.iff1 = z.iff2 = True
        hook, state = m.inject("sr_map_data6_out", "nmi")
        borrow((0xDFF0, 16), hook=hook)
        self.assertTrue(state.get("resumed"))
        self.assertEqual(m.rd16("ct_nmi_count"), 1)
        mapping(6, 0x90, 6)
        self.assertEqual(z.rd(0xDFF0), 0x81)

        m.wr8("ipc_depth", 2)
        borrow(refused)
        m.run_to("_kos_borrow_release", "ct_stop", sp)
        mapping(6, 0x90, 6)
        m.wr8("ipc_depth", 1)
        borrow(refused, direction=4)
        mapping(6, 0x90, 6)

        # Replacement retains the displaced page across both caller pages.
        borrow((0xC000, 48), offset=16)
        mapping(6, 0x91, 6)
        self.assertEqual(z.rd(0xC000), 0x42)
        hook, state = m.inject("sr_map_data6_out", "irq")
        m.run_to("_kos_borrow_release", "ct_stop", sp, hook)
        self.assertTrue(state.get("fired"))
        self.assertEqual(m.rd16("ct_irq_count"), 1)
        self.assertEqual((z.sp, z.iff1, z.iff2), (sp, True, True))
        mapping(6, SYSTEM[6], 0)

        m.write(endpoint + layout["IPC_EP_DATA6"], (DATA6,))
        borrow(refused)
        m.write(endpoint + layout["IPC_EP_DATA5"], (0,))
        z.iff1 = z.iff2 = False
        borrow((0xBFF0, 8), length=8, direction=1)
        mapping(5, 0x90, 5)
        m.run_to("_kos_borrow_release", "ct_stop", sp)
        mapping(5, SYSTEM[5], 0)

    def test_placement(self):
        p = self.place
        self.assertTrue(all(t["one_page"] for t in p["tables"].values()), p["tables"])
        self.assertTrue(p["fixed_in_nucleus"] and p["fixed_disjoint"], p["areas"])
        self.assertTrue(p["common_below_dat_state"], p["areas"])
        self.assertTrue(p["rst20_vector"])
        self.assertLessEqual(p["ipc_call_bytes"]["common"], 126)


if __name__ == "__main__":
    unittest.main()
