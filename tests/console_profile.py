#!/usr/bin/env python3
"""Console cost profile: where one console character's T-states go.

A script, not a unittest.  It splices `iobench.exe` into the production
image's store, boots to the shell, runs the bench, and charges every
instruction's T-states (the step delta) to a bucket by the PC and the
active bank latch at the step's start.  The row spans match the bench's
own measurement: from the first entry to the row's key call - after the
row's first clock reading - to the entry of the row's second
clock reading.  The two readings are the bench's instrument (subtracted
from its reported total), so they stay outside the span.  Because
printf itself puts characters, the TIMER destination and the linked
row fields identify each batch before its first operation.

The flat EXE, its checked hash, linked symbols, XL4 object extents and
SDCC listings identify the foreground implementation. The row begins
only on a matching child PID, working map and entry bytes. CPU charges
separate interrupt handling from foreground libcon, libgfx and IPC, with
independent counts of VDP commands, selector changes and VRAM traffic.

The bench subtracts two full clock readings from every batch although
only one falls inside the interval, so its printed totals underreport by
about one reading; the check below adds the calibration loop's measured
reading cost back before the 1% comparison.

Simulator model note: V9958Peer keeps every command busy a fixed 400
instruction counts, so the CE-wait and command figures are CPU-side
only; the board rows answer the engine and WAIT questions.

Usage: python3 tests/console_profile.py
"""

import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(ROOT, "tools"))

from linked_entry import LinkedProgram, ChildCalls  # noqa: E402
import romfspack  # noqa: E402
from replay import splice_store  # noqa: E402
from replay import ConsoleReplay, STEP_LIMIT  # noqa: E402
from z80sim import Ctc, read_symbols  # noqa: E402

BUILD = os.path.join(ROOT, "build", "sys")
MODULES = os.path.join(BUILD, "modules")
IMAGE = os.path.join(ROOT, "build", "konaos.bin")
KERNEL_MAP = os.path.join(ROOT, "build", "konaos.map")
STORE = os.path.join(BUILD, "store.json")
PROGRAM_MAP = os.path.join(BUILD, "user", "iobench", "iobench.map")
IOBENCH = os.path.join(BUILD, "user", "iobench.exe")

ROWS = (
    ("con.putchar", "_putchar"),
    ("con.printf", "_printf"),
    ("con.write", "_console_write"),
    ("con.mixed", "_console_write"),
    ("con.space", "_console_write"),
    ("con.held", "_console_write"),
)
CHARS = 2000

ROW_RE = re.compile(
    r"iobench:\s+(con\.\w+)\s+ops\s+(\d+)\s+bytes\s+(\d+)\s+min\s+(\d+)"
    r"\s+mean\s+(\d+)\s+max\s+(\d+)\s+per-byte\s+(\d+)")

BUCKETS = [
    "SDK, program and libc", "session and routing", "terminal parser",
    "terminal text loop", "screen and cursors", "scroll", "glyph emission",
    "VDP commands", "CE wait", "VDP access", "kernel and IPC", "interrupt",
]


def die(message):
    print("console_profile.py: %s" % message, file=sys.stderr)
    sys.exit(1)


# --- store splicing (the bench's program into the production store) ------



def pack_store_with_bench():
    tmp = tempfile.mkdtemp(prefix="console-profile-store-")
    manifest = json.loads(Path(STORE).read_text())
    manifest["files"] = [entry for entry in manifest["files"]
                         if entry["type"] == "MOD" or entry["name"].lower() in
                         ("drivers.man", "shell.exe", "monitor.exe")]
    manifest["files"].append({"name": "iobench.exe", "type": "EXE",
                              "path": IOBENCH})
    out_json = os.path.join(tmp, "store.json")
    Path(out_json).write_text(json.dumps(manifest))
    stream, _report = romfspack.pack(out_json,
                                     os.path.join(tmp, "store.romfs"),
                                     objdir=MODULES)
    image = splice_store(Path(IMAGE).read_bytes(), stream)
    shutil.rmtree(tmp, ignore_errors=True)
    return image


class ProfileReplay(ConsoleReplay):
    def __init__(self, image):
        self.root = ROOT
        self.subdir = "build"
        self.image_name = "console-profile.bin"
        self.image = image
        self.syms = read_symbols(KERNEL_MAP)


# --- ranges from the build outputs ---------------------------------------

def parse_lst_functions(lst_path):
    """{name: offset} for an SDCC listing's `; Function name` blocks."""
    with open(lst_path) as handle:
        lines = handle.read().splitlines()
    functions = {}
    for index, line in enumerate(lines):
        match = re.match(r"\s*\d+\s+;\s*Function\s+(\w+)", line)
        if not match:
            continue
        for probe in lines[index + 1:index + 6]:
            found = re.match(r"\s*([0-9A-Fa-f]{8})\s+\d+\s+(\S+):", probe)
            if found:
                functions[match.group(1)] = int(found.group(1), 16)
                break
    return functions


def build_ranges():
    """Resolve each selected CODE contribution using all its public anchors."""
    program = LinkedProgram(IOBENCH)
    sdk = Path(BUILD) / "user/sdk"
    gfx = sdk / "gfx/backends/v9958"
    charges = ["SDK, program and libc"] * 0xe000

    def contribution(path, bucket):
        """Reject a moved or mismatched listing before assigning PCs."""
        raw = path.with_suffix(".rel").read_text()
        area = raw.split("A _CODE size ")[1].split("\nA ")[0]
        size = int(area.split()[0], 16)
        bases = {program.address(name) - int(offset, 16)
                 for name, offset in re.findall(r"^S (\S+) Def([0-9A-F]+)", area, re.M)}
        base, = bases
        assert 0x100 <= base < base + size <= len(charges)
        charges[base:base+size] = [bucket] * size
        return base

    for member in ("console_proto", "con_route", "con/session"):
        contribution(sdk / member, "session and routing")
    for member, bucket, selected in (
            (sdk / "con/terminal", "terminal parser", {"term_write": "terminal text loop"}),
            (gfx / "gfx_console", "screen and cursors", {"screen_scroll": "scroll"})):
        base = contribution(member, bucket)
        functions = parse_lst_functions(member.with_suffix(".lst"))
        for name, key in selected.items():
            lo = base + functions[name]
            hi = base + min(offset for offset in functions.values() if base + offset > lo)
            assert lo == program.address("_" + name)
            charges[lo:hi] = [key] * (hi-lo)
    contribution(gfx / "gfx_emit", "glyph emission")
    contribution(gfx / "gfx_cmd", "VDP commands")
    contribution(gfx / "v9958_io", "VDP access")
    lo = program.address("_gfx_v9958_io_wait_command")
    hi = program.address("_gfx_v9958_io_wait_vblank")
    charges[lo:hi] = ["CE wait"] * (hi-lo)
    return charges, program


def batch_fields(program):
    """Decode relocated operands of the bench's static batch markers."""
    listing = Path(BUILD, "user/iobench/iobench.lst")
    source = listing.read_text()
    base = program.address("_main") - parse_lst_functions(listing)["main"]
    header = int.from_bytes(program.image[24:28], "little")
    fields = {}
    for name, opcode in (("batch_start_clock", 0x21), ("batch_end_clock", 0x21),
                         ("row_name", 0x22), ("row_bytes", 0x11)):
        match = re.search(r"^\s*([0-9A-F]{8}) %02Xr..r.. .*?\bld\s+.*?_%s\b" %
                          (opcode, name), source, re.M)
        assert match, name
        at = header + base + int(match[1], 16) - 0x100
        assert program.image[at] == opcode
        fields[name] = int.from_bytes(program.image[at+1:at+3], "little")
    return fields


def traffic(z):
    """Snapshot independently observed operations for one row boundary."""
    return (len(z.vdp.commands), len(z.vdp.reg_writes), len(z.vdp.vram_writes),
            len(z.vdp.status_reads))


def run_profile(replay, z, ranges, program):
    """Step through the bench and charge each row span's T-states."""
    timer_now = program.address("_timer_now")
    spans = []
    glyph_start = len(z.glyphs)
    irq = 0
    child_pages = None

    print("console_profile.py: booting to the shell", flush=True)
    replay.boot_to_shell(z)
    calls = ChildCalls(replay, z, program)
    z.hid.hid_queue.extend(b"/system/iobench.exe\r")

    row_index = 0
    phase = "wait-clock"
    fields = batch_fields(program)
    span = None
    # The bench subtracts two full clock readings from every batch even
    # though only one falls inside the interval, so its totals underreport
    # by about one reading.  The calibration loop's back-to-back readings
    # measure that cost here, for the check below.
    last_call = None
    calibration = []

    started = time.time()
    for _step in range(STEP_LIMIT):
        pc = z.pc
        op = z.rd(pc)
        pending = z.nmi_pending or (z.int_pending and z.iff1 and not z.ei_delay and z.im == 2)
        if pending:
            irq += 1
        reti = not pending and op == 0xed and z.rd(pc+1) in (0x4d, 0x45)
        is_timer_call = (not irq and pc == timer_now and calls.active(z)
                         and program.here(z, "_timer_now"))

        if phase == "wait-clock":
            if is_timer_call and not pending:
                row = ROWS[row_index][0].encode() + b"\0"
                address = z.rd16(fields["row_name"])
                live = bytes(z.rd(address + offset) for offset in range(len(row)))
                if live == row and z.de == fields["batch_start_clock"]:
                    size = fields["row_bytes"]
                    assert (z.rd16(size), z.rd16(size + 2)) == (CHARS, 0)
                    phase = "wait-key"
                elif row_index == 0 and not address:
                    if last_call is not None:
                        calibration.append(z.tstates - last_call)
                    last_call = z.tstates
        elif phase == "wait-key":
            if not irq and program.here(z, ROWS[row_index][1]) and calls.active(z):
                child_pages = tuple(z.mapper.entries[8:15])
                span = {"start": z.tstates, "buckets": dict.fromkeys(BUCKETS, 0),
                        "traffic": traffic(z), "interrupts": 0}
                phase = "measure"
        elif phase == "measure":
            if is_timer_call and not pending:
                assert z.de == fields["batch_end_clock"]
                span["end"] = z.tstates
                assert sum(span["buckets"].values()) == span["end"] - span["start"]
                commands, regs, writes, reads = span["traffic"]
                changes = z.vdp.reg_writes[regs:]
                vram = z.vdp.vram_writes[writes:]
                print(ROWS[row_index][0], "commands", len(z.vdp.commands)-commands,
                      "status", len(z.vdp.status_reads)-reads, "interrupts", span["interrupts"],
                      "selectors", sum(reg == 15 for _, reg, _ in changes),
                      "glyph bytes", sum(at < 65536 for at, _ in vram),
                      "cursor bytes", sum(0x1f200 <= at < 0x1f204 for at, _ in vram))
                assert vram or len(z.vdp.commands) > commands
                spans.append(span)
                span = None
                if row_index + 1 < len(ROWS):
                    row_index += 1
                    phase = "wait-clock"
                else:
                    phase = "finish"

        if phase == "measure":
            if irq:
                span["interrupts"] += int(bool(pending))
                bucket = "interrupt"
            elif pc < 0xe000 and z.mapper.dat_bank == 1:
                assert z.mapper.entries[8 + (pc >> 13)] == child_pages[pc >> 13]
                bucket = ranges[pc]
            else:
                bucket = "kernel and IPC"
        before = z.tstates
        replay.feed(z)
        z.step()
        if reti and irq:
            irq -= 1
        if phase == "measure":
            span["buckets"][bucket] += z.tstates - before

        if _step % 0x1FFF == 0:
            replay.pump(z)
            transcript = "".join(z.glyphs[glyph_start:])
            if "PANIC" in transcript:
                die("the replay panicked")
            if phase == "finish" and \
                    "iobench: vdp.hmmm" in transcript:
                break
    else:
        replay.pump(z)
        die("the bench did not finish within the step limit "
            "(phase %s, row %d, pc=%04X)"
            % (phase, row_index, z.pc))

    elapsed = time.time() - started
    assert len(calibration) == 65, calibration
    reading_cost = sorted(calibration)[len(calibration) // 2]
    print("console_profile.py: profiled %d spans in %.1f s; "
          "clock reading cost %d T-states"
          % (len(spans), elapsed, reading_cost))

    replay.pump(z)
    transcript = "".join(z.glyphs[glyph_start:])
    parsed = {}
    # The 85-column console wraps long row lines mid-token; removing the
    # model's line breaks restores the logical lines for the parser.
    for match in ROW_RE.finditer(transcript.replace("\n", "")):
        assert int(match.group(3)) == CHARS
        parsed[match.group(1)] = {
            "ops": int(match.group(2)),
            "total": int(match.group(2)) * int(match.group(5)),
        }
    for name in ROWS:
        if name[0] not in parsed:
            print("missing row %s; transcript tail: %r"
                  % (name[0], transcript[-500:]))
            die("the bench output has no %s row" % name[0])
    return spans, parsed, reading_cost


def report(spans, parsed, reading_cost):
    print()
    print("T-states per character per bucket (per console row):")
    print("%-32s" % "bucket" +
          "".join("%12s" % row[0] for row in ROWS))
    for name in BUCKETS:
        cells = []
        for index in range(len(ROWS)):
            value = spans[index]["buckets"][name]
            cells.append("%12d" % (value // CHARS))
        print("%-32s" % name + "".join(cells))
    print()
    print("bucket sums against the bench's own totals (+ one clock "
          "reading, which the bench's subtraction underreports):")
    ok = True
    for index, (row_name, _key) in enumerate(ROWS):
        span = spans[index]
        total = span["end"] - span["start"]
        bench = parsed[row_name]["total"] + reading_cost
        delta = total - bench
        pct = 100.0 * abs(delta) / bench if bench else 0.0
        verdict = "OK" if pct <= 1.0 else "MISMATCH"
        ok = ok and pct <= 1.0
        print("  %-10s profile %8d  bench %8d  delta %+7d (%5.2f%%)  %s"
              % (row_name, total, bench, delta, pct, verdict))
        if pct > 1.0:
            detail = {name: span["buckets"][name] for name in BUCKETS}
            print("    buckets: " +
                  "  ".join("%s=%d" % (name, detail[name])
                            for name in BUCKETS))
    return ok


def main():
    if not os.path.isfile(IOBENCH):
        die("build/user/iobench.exe has not been built")
    image = pack_store_with_bench()
    replay = ProfileReplay(image)
    z = replay.make_cpu()
    # The production clock: the bench measures with the TIMER driver,
    # which the CTC drives in the replay.
    Ctc().attach(z)
    ranges, program = build_ranges()
    spans, parsed, reading_cost = run_profile(replay, z, ranges, program)
    return 0 if report(spans, parsed, reading_cost) else 1


if __name__ == "__main__":
    sys.exit(main())
