#!/usr/bin/env python3
"""KonaOS native Mk2 map/layout checker.

Usage:
    mapcheck.py mk2 --cold-stems <residency.json>
    mapcheck.py mk2 --link <residency.json> <memory.inc> <objdir>
                <outdir> <veneers.asm>
    mapcheck.py mk2 <image.map> <residency.json> <memory.inc>
                [--objdir DIR] [--drivers drivers.plan.json]

The fixed region occupies system DAT entries 1-2 below the driver and ISR
stacks. Each declared cold set occupies entries 3-4; set n links at
n*10000h+6000h. The copy windows contain no linked bytes. Common code,
data, mapping continuations and six nucleus stacks obey their reservations
and packed ceiling. Objects belong to exactly one region, driver-reachable
code remains fixed, and external cold-data references fail validation.
The linker writes cold-set objects and fixed call veneers from the same
residency declaration used by the final map check.
"""

import json
import os
import re
import sys
from pathlib import Path

def parse_inc(path):
    """Parse NAME = value declarations from a platform .inc file."""
    values = {}
    for line in Path(path).read_text().splitlines():
        line = line.split(";")[0].strip()
        match = re.match(r"([A-Za-z_]\w*)\s+=\s+(0[xX][0-9a-fA-F]+|\d+)$", line)
        if match:
            values[match.group(1)] = int(match.group(2), 0)
    return values


def parse_memory_inc(path):
    """Parse the layout declarations in platform/zephyr80mk2/private/memory.inc."""
    return parse_inc(path)


# Nucleus residency classification (config/residency-mk2.json).  One entry per
# kernel object; mapcheck fails the build when a fixed-required object is
# compiled into the cold areas, and the derive step uses the tiers to
# split the fixed-core ledger into `required` and `overflow`.

# Fixed-core areas: the bytes of a fixed-required object that must link
# inside 2000h-5FFFh.
FIXED_AREAS = ("_CODE", "_HOME", "_INITIALIZER", "_GSINIT", "_GSFINAL",
               "_DATA", "_INITIALIZED")

# Cold-half areas: a fixed-required object must contribute no bytes here.
COLD_AREAS = ("_WINDOW", "_WINDOW_DATA")

REL_AREA_LINE = re.compile(r"^A (\S+) size ([0-9A-F]+) flags (\d+) addr ")


def rel_area_sizes(objdir):
    """Per-object area byte counts from a build directory's .rel files."""
    sizes = {}
    for name in sorted(os.listdir(objdir)):
        if not name.endswith(".rel"):
            continue
        areas = {}
        with open(os.path.join(objdir, name), errors="replace") as handle:
            for line in handle:
                match = REL_AREA_LINE.match(line)
                if match:
                    areas[match.group(1)] = int(match.group(2), 16)
        sizes[name[:-4]] = areas
    return sizes


# Fixed-core loadable sections whose exclusive maximum end defines the
# fixed code end in derived builds.  The cold half's loadable section is
# `_WINDOW`, measured separately.


# Packed permanent common content in physical bank 0 (E000h-FCFFh).  The
# fixed absolute reservations above it (IM2 vector page, IRQ transition
# state, ROM-access stub) are declared separately and are not part of this
# run, so these two areas are the whole "used" figure the common ledger
# reports.


# Owned areas and their allowed placement range.  Fixed-core sections must
# end below the window; the cold areas live in the cold half, with the
# cold runtime data straight after the linked cold code.

# Every routine that changes the memory mapping, or is needed immediately
# after a mapping change, must be common-resident.

# Common-resident only if the image links them.  Same reason as above, but
# not every image links these objects, so their absence is not an error:
# an image that does link them must place them in common memory, never in
# the fixed core or the cold half.

# Bank-7 internal routines (visible only while mode 11 is active).

# The entries of the driver bootstrap interface (`struct driver_api`,
# drivers/include/driver.h; the table is kernel/ipc/ipc.c's `ipc_api`).
# A resident driver calls every one of them from its own window - mode 10
# over bank 6 - where bank 7 shows only the fixed core 2000h-5FFFh and the
# common region E000h-FCFFh.  An entry that links into the 6000h window is
# not visible there at all, so the driver's call would execute whatever
# the window shows.  The kernel exports the entries as globals so their
# addresses travel in the map; an image without the IPC substrate links
# none of them and skips the check.

# The nucleus has no device registry: discovery is the host-built `/dev`
# publication table plus the driver API, and the drivers are bank-6
# images.  Any symbol with these prefixes must at least stay in bank 7,
# never in common memory.

# Production images must not link any acceptance artifact: static driver
# symbols, target-test runners/results and their generic seam hooks, CTC0
# acceptance helpers, an IRQ vector lookup, fixture catalogs, embedded boot
# catalogs (the boot reads the store), or test SIO module entries.
# Enabled with --production (the Makefile passes it for non-acceptance
# images).
PRODUCTION_FORBIDDEN = (
    "_driver_init_static",
    "_boot_drivers",
    "_driver_static_",
    "_m3_",
    "_m4_selftest",
    "_m4_fixture",
    "_mod_fixture",
    "_z4_fixture",
    "_z4_module_boot",
    "_mod_catalog",
    "_target_test",
    "_kos_run_",
    "_kos_target_test_",
    "_kos_ctc0_",
    "_platform_ctc0_",
    "_platform_irq_vector",
    "_m7_",
    "_m8",
    "_ace_",
    "_sio_module_irq",
    "_sio_irq_module",
    "_sio_fail_module",
)

# The SIO driver exists only as a bank-6 image.  Any linked SIO symbol
# means a static copy is in the kernel image.
STATIC_SIO_PREFIXES = ("_sio_", "_sio0b_", "_sio_driver")

# The IOC driver is a bank-6 image too: any linked `_ioc_` symbol means a
# static copy is in the kernel image.
STATIC_IOC_PREFIXES = ("_ioc_",)

# The HID driver is a bank-6 image as well; any linked `_hid_` symbol
# means a static copy is in the kernel image.
STATIC_HID_PREFIXES = ("_hid_",)

# The V9958 video driver is a bank-6 image too; any linked `_v9958_`
# symbol means a static copy is in the kernel image.
STATIC_V9958_PREFIXES = ("_v9958_",)

# The nucleus has no relocating module loader: drivers are host-linked
# bank-6 images.  Any symbol with these prefixes must stay in bank 7.


# ROMFS reader routines: bank-7 code only.  `_romfs_lookup_ci` is the
# single ASCII-folded lookup (architecture 4.6), so every image links this
# one name.


# The directory accessor the /system provider's enumeration needs
# (kernel/romfs/romfs.c).  Every image links it.

# The VFS: the router, the providers, the handle pool, the path helpers
# and the workspace, all below the ISR stack.


# Process/EXE code and state: bank 7 only, below the ISR stack (the
# common-resident gates are listed in COMMON_ROUTINES instead).


# Diagnostic syscall bodies and the shared dispatcher helpers: bank-7
# kernel code only.  They reuse the common copy gate, so they add no
# permanent-common symbol.
DIAG_BANK7_ROUTINES = (
    "_kos_diag_mem_read",
    "_kos_diag_mem_write",
    "_kos_diag_io_in",
    "_kos_diag_io_out",
    "_kos_diag_bank_info",
    "_kos_diag_system_info",
    "_kos_diag_hw_in",
    "_kos_diag_hw_out",
    "_kos_syscall_success",
    "_kos_syscall_error",
    "_kos_syscall_block_ok",
)


# Process transition state and the syscall copy staging block (common RAM).


# Exec continuation state: KOS_EXEC_MAX_DEPTH levels, with
# KOS_EXEC_MAX_DEPTH - 1 gate-frame save areas of KOS_EXEC_FRAME_SAVE
# bytes (kernel/include/process.h; pinned here so a mismatch fails the
# production map rather than silently truncating a saved frame).

# ROM-access transition state: permanent common memory only.  The
# staging buffer and saved latch/IFF/request state are what the
# mode-00 window depends on; the transition itself is a mirrored,
# stackless stub, so there is deliberately no transition stack.

# Transition-critical state block (common RAM).


class MapError(Exception):
    """The linked map violates the KonaOS memory contract."""


def parse_map(text):
    """Return (areas, symbols) from an sdldz80 wide map."""
    areas = {}
    symbols = {}
    for line in text.splitlines():
        area = re.match(r"\s*([A-Za-z_.][\w.]*)\s+([0-9A-Fa-f]{8})\s+([0-9A-Fa-f]{8}) =", line)
        if area:
            name, addr, size = area.group(1), int(area.group(2), 16), int(area.group(3), 16)
            if name != ".ABS.":
                areas[name] = (addr, size)
            continue
        sym = re.match(r"\s*([0-9A-Fa-f]{8})\s+(\S+)", line)
        if sym:
            symbols[sym.group(2)] = int(sym.group(1), 16)
    return areas, symbols


# Symbols that must stay reachable while the window shows another bank:
# the gates, the dispatch bodies and data, the copy primitives and their
# staging, and the upcall shim (driver code an interrupt can dispatch
# into is fixed by construction, in bank 6).  A symbol is acceptable in
# the fixed region (2000h-5FFFh) or in the permanently mapped common window
# (E000h+), never inside the cold half.

# Cold (cold-half-resident) objects: their absence is not an error (an
# object can be reclassified), but a symbol that exists and sits in the
# fixed region is one.  The syscall gate clears the page field before
# dispatching, so the dispatcher and the boot/idle path only ever run
# with P = 0 and live in the cold half.


def check_symbol_exclusions(symbols, production=False):
    """Reject embedded drivers and acceptance-only production symbols."""
    if production:
        for name, addr in symbols.items():
            if addr == 0:
                continue
            for prefix in PRODUCTION_FORBIDDEN:
                if name.startswith(prefix):
                    raise MapError(
                        "acceptance symbol %s at %04Xh must not be linked "
                        "into a production image" % (name, addr)
                    )

    # The drivers are bank-6 images; the nucleus links no driver symbol
    # at all.
    for name, addr in symbols.items():
        if addr == 0:
            continue
        for prefixes, what in (
                (STATIC_SIO_PREFIXES, "SIO"),
                (STATIC_IOC_PREFIXES, "IOC"),
                (STATIC_HID_PREFIXES, "HID"),
                (STATIC_V9958_PREFIXES, "V9958")):
            if name.startswith(prefixes):
                raise MapError(
                    "static %s symbol %s at %04Xh must not be linked; the "
                    "driver is a bank-6 driver image"
                    % (what, name, addr))


# --- Zephyr-80 Mk2 (architecture 2.7.6, config/residency-mk2.json) ---------
#
# The native residency file lists every nucleus object in the fixed region (system
# entries 1-2) or in one cold set (a page pair mapped at entries 3-4 for
# the code that runs in it), and records the system DAT layout; `mk2
# --link` builds the link from the objects (the cold-set areas and the
# veneers) and `mk2` checks the linked map and the objects against it.

MK2_FORMAT = "kos-residency-mk2/2"
MK2_FIXED_AREAS = FIXED_AREAS
MK2_COLD_AREAS = COLD_AREAS
MK2_COMMON_AREAS = ("_COMMON", "_COMMON_DATA")
# Cold set n's code and data areas in the link: set 0 keeps the compiled
# names, set n >= 1 is renamed and based at n * 10000h + 6000h (the linker
# truncates every reference to 16 bits, so the code runs at 6000h).
MK2_SET_STRIDE = 0x10000
# A veneer's name: the referenced symbol with this prefix.
MK2_VENEER_PREFIX = "__cold"

# The asm-sized tables of kernel/memory/mk2/{banking,view_ops}.asm against
# the C constants that size their users: (first symbol, end symbol,
# header, constant, bytes per row).
MK2_TABLES = (
    ("_kos_dat_images", "_kos_dat_images_end", "kernel/include/process.h",
     "PROCESS_TABLE_SIZE", 8),
    ("kos_dat_gate_shadow", "kos_dat_gate_shadow_end", "abi/kos/process.h",
     "KOS_EXEC_MAX_DEPTH", 12),
    ("_kos_views", "_kos_views_end", "kernel/memory/mk2/view.h",
     "KOS_VIEW_MAX", 13),
    ("_kos_zone_state", "_kos_zone_state_end", "kernel/include/process.h",
     "PROCESS_TABLE_SIZE", 8),
    ("_kos_acts", "_kos_acts_end", "kernel/memory/mk2/view.h",
     "KOS_ACT_MAX", 4),
)


def mk2_set_areas(index):
    """The (code, data) area names of cold set `index` in the link."""
    if index == 0:
        return MK2_COLD_AREAS
    return ("_COLD%d" % index, "_COLD%d_DATA" % index)


class Mk2Residency:
    """One parsed residency-mk2 file."""

    def __init__(self, regions, fixed, sets, driver_api, never=(),
                 remaps=()):
        self.regions = regions
        self.fixed = fixed
        self.sets = sets
        self.driver_api = driver_api
        self.never = set(never)     # system entries never remapped
        self.remaps = list(remaps)  # driver_call_remaps rows

    @property
    def cold(self):
        return [name for members in self.sets for name in members]

    def region_of(self, stem):
        """'fixed', a set index, or None for an unplaced object."""
        if stem in self.fixed:
            return "fixed"
        for index, members in enumerate(self.sets):
            if stem in members:
                return index
        return None


def load_mk2_residency(path):
    """The Mk2Residency of a residency file."""
    with open(path) as handle:
        data = json.load(handle)
    if data.get("format") != MK2_FORMAT:
        raise MapError("%s is not a %s file" % (path, MK2_FORMAT))
    regions = {}
    for name, (lo, hi) in data.get("regions", {}).items():
        regions[name] = (int(lo, 16), int(hi, 16))
    for name in ("fixed", "cold", "copy_windows", "common"):
        if name not in regions:
            raise MapError("%s: no %s region" % (path, name))
    fixed = list(data.get("fixed", ()))
    sets = [list(members) for members in data.get("cold_sets", ())]
    if not sets:
        raise MapError("%s: no cold set" % path)
    placed = list(fixed)
    for members in sets:
        placed.extend(members)
    twice = sorted(name for name in set(placed) if placed.count(name) > 1)
    if twice:
        raise MapError("%s: placed twice: %s" % (path, ", ".join(twice)))
    driver_api = list(data.get("driver_api", ()))
    outside = sorted(set(driver_api) - set(fixed))
    if outside:
        raise MapError("%s: driver_api objects not fixed: %s"
                       % (path, ", ".join(outside)))
    entries = [row.get("entry") for row in data.get("system_dat", ())]
    if entries != list(range(8)):
        raise MapError("%s: system_dat must list entries 0-7" % path)
    never = [row["entry"] for row in data["system_dat"]
             if row.get("remapped") == "never"]
    remaps = list(data.get("driver_call_remaps", ()))
    for row in remaps:
        if not row.get("entries") or \
                not set(row["entries"]) <= set(range(8)) or \
                not row.get("stack") or not row.get("by"):
            raise MapError("%s: driver_call_remaps row %r needs entries "
                           "0-7, by and stack" % (path, row))
    return Mk2Residency(regions, fixed, sets, driver_api, never, remaps)


def c_constant(path, name):
    """The first `#define name value` of a C source, as an integer."""
    with open(path) as handle:
        for line in handle:
            match = re.match(r"\s*#\s*define\s+%s\s+(\w+)" % name, line)
            if match:
                return int(match.group(1).rstrip("uU"), 0)
    raise MapError("%s defines no %s" % (path, name))


# --- the cold-set link (mapcheck.py mk2 --link) ------------------------------

REL_SYMBOL_LINE = re.compile(r"^S (\S+) (Def|Ref)([0-9A-Fa-f]+)\s*$")


def read_rel(path):
    """(lines, definitions {symbol: area}, references [symbol]) of a .rel."""
    with open(path, errors="replace") as handle:
        lines = handle.read().splitlines()
    definitions = {}
    references = []
    area = None
    for line in lines:
        match = REL_AREA_LINE.match(line)
        if match:
            area = match.group(1)
            continue
        match = REL_SYMBOL_LINE.match(line)
        if match:
            if match.group(2) == "Def":
                definitions[match.group(1)] = area
            else:
                references.append(match.group(1))
    return lines, definitions, references


def mk2_cold_link(residency, objdir, outdir):
    """Write the link's objects to `outdir` and return the veneer table.

    Every object of `objdir` is copied, with set n >= 1's cold areas
    renamed (mk2_set_areas), and every reference from outside a cold set
    to a code symbol inside it renamed to the symbol's veneer.  A data
    reference into a set from outside it, a reference from a driver_api
    object into any set, an unplaced object and a veneer name that is
    already a symbol are errors.  Returns [(veneer, symbol, set)], sorted.
    """
    rels = {}
    for name in sorted(os.listdir(objdir)):
        if name.endswith(".rel"):
            rels[name[:-4]] = read_rel(os.path.join(objdir, name))
    unplaced = sorted(stem for stem in rels
                      if residency.region_of(stem) is None)
    if unplaced:
        raise MapError("unplaced Mk2 objects: %s" % ", ".join(unplaced))
    owner = {}
    for stem, (_lines, definitions, _refs) in rels.items():
        for symbol, area in definitions.items():
            if symbol.startswith("."):
                continue
            owner[symbol] = (stem, area)
    veneers = {}
    rename = {}
    for stem, (_lines, _definitions, references) in rels.items():
        here = residency.region_of(stem)
        for symbol in references:
            if symbol not in owner:
                continue
            target, area = owner[symbol]
            where = residency.region_of(target)
            if where == "fixed" or where == here or \
                    area not in MK2_COLD_AREAS:
                continue
            if stem in residency.driver_api:
                raise MapError(
                    "%s (driver_api) references %s in cold set %d: a "
                    "driver's call cannot reach a cold set"
                    % (stem, symbol, where))
            if area != MK2_COLD_AREAS[0]:
                raise MapError(
                    "%s references %s, data of cold set %d: a set's data "
                    "is visible only to its own code" % (stem, symbol,
                                                         where))
            veneer = MK2_VENEER_PREFIX + symbol
            if veneer in owner:
                raise MapError("veneer name %s is already a symbol"
                               % veneer)
            veneers[veneer] = (symbol, where)
            rename.setdefault(stem, set()).add(symbol)
    os.makedirs(outdir, exist_ok=True)
    for stem, (lines, _definitions, _references) in rels.items():
        where = residency.region_of(stem)
        renamed = rename.get(stem, set())
        out = []
        for line in lines:
            match = REL_AREA_LINE.match(line)
            if match and where not in ("fixed", 0):
                code, data = mk2_set_areas(where)
                name = {MK2_COLD_AREAS[0]: code,
                        MK2_COLD_AREAS[1]: data}.get(match.group(1))
                if name is not None:
                    line = "A %s%s" % (name, line[2 + len(match.group(1)):])
            match = REL_SYMBOL_LINE.match(line)
            if match and match.group(2) == "Ref" and \
                    match.group(1) in renamed:
                line = "S %s%s Ref%s" % (MK2_VENEER_PREFIX, match.group(1),
                                          match.group(3))
            out.append(line)
        with open(os.path.join(outdir, stem + ".rel"), "w") as handle:
            handle.write("\n".join(out) + "\n")
    return sorted((veneer, symbol, where)
                  for veneer, (symbol, where) in veneers.items())


def mk2_veneer_asm(veneers, first_page):
    """The generated veneers: each calls kos_cold_call with its target and
    its set's two pages (cold set n is SRAM first_page + 2n, + 2n + 1)."""
    out = ["; Generated by tools/mapcheck.py mk2 --link from",
           "; config/residency-mk2.json: one veneer per code symbol that is",
           "; referenced from outside its cold set (kernel/memory/mk2/",
           "; cold_call.asm).  Do not edit.",
           "",
           "\t.module cold_veneers",
           "\t.globl kos_cold_call"]
    for veneer, symbol, _where in veneers:
        out.append("\t.globl %s, %s" % (veneer, symbol))
    out += ["", "\t.area _CODE", ""]
    for veneer, symbol, where in veneers:
        page = first_page + 2 * where
        out += ["%s::" % veneer,
                "\tcall\tkos_cold_call",
                "\t.dw\t%s" % symbol,
                "\t.db\t0x%02X, 0x%02X\t; cold set %d" % (page, page + 1,
                                                          where)]
    return "\n".join(out) + "\n"


def mk2_area_extent(areas, symbols, names):
    """(lowest start, highest end) of the named areas holding bytes, or
    None.  Empty areas carry only their s__/l__ symbols."""
    spans = []
    for name in names:
        start = symbols.get("s_" + name, areas.get(name, (None, 0))[0])
        size = symbols.get("l_" + name, areas.get(name, (0, 0))[1])
        if start is not None and size:
            spans.append((start, start + size))
    if not spans:
        return None
    return min(lo for lo, _ in spans), max(hi for _, hi in spans)


# A stack: a symbol pair X_stack (its base) and X_stack_top (its top).
MK2_STACK_TOP_SUFFIX = "_stack_top"


def mk2_stacks(symbols):
    """{base symbol: (base, top)} of every stack pair with bytes."""
    stacks = {}
    for name, top in symbols.items():
        if name.endswith(MK2_STACK_TOP_SUFFIX):
            base = name[:-len("_top")]
            if base in symbols and top > symbols[base]:
                stacks[base] = (symbols[base], top)
    return stacks


def mk2_entries(span):
    """The system entries (8 KiB each) a span [lo, hi) touches."""
    lo, hi = span
    return set(range(lo >> 13, ((hi - 1) >> 13) + 1))


def mk2_driver_stacks(plan_path):
    """[(driver, stack, base, top)]: each resident driver's private
    stacks, the stack pairs of its image report (the .report.json of each
    container the plan lists, beside the plan), at the segment's linked
    base."""
    with open(plan_path) as handle:
        plan = json.load(handle)
    stacks = []
    for driver in plan.get("drivers", ()):
        stem = os.path.splitext(os.path.basename(driver["container"]))[0]
        report = os.path.join(os.path.dirname(plan_path),
                              stem + ".report.json")
        with open(report) as handle:
            data = json.load(handle)
        bases = {segment["role"]: segment["base"]
                 for segment in data.get("segments", ())}
        located = {}
        for name, offset in data.get("symbols", {}).items():
            role = data.get("symbol_segments", {}).get(name)
            if role in bases:
                located[name] = bases[role] + offset
        for name, (lo, hi) in sorted(mk2_stacks(located).items()):
            stacks.append((driver["name"], name, lo, hi))
    return stacks


def check_mk2_stacks(symbols, residency, plan_path=None):
    """No stack lies in a system entry that is remapped while it is in
    use.  Every nucleus stack lies in entries that are never remapped; a
    driver_call_remaps row names a nucleus stack or the caller's; and
    each driver's private stack lies outside every entry a service
    remaps on the caller's stack.  Returns (nucleus, driver) stack
    counts."""
    stacks = mk2_stacks(symbols)
    for name, span in sorted(stacks.items()):
        bad = sorted(mk2_entries(span) - residency.never)
        if bad:
            raise MapError("nucleus stack %s %04Xh-%04Xh lies in system "
                           "entry %d, which a call remaps"
                           % (name, span[0], span[1] - 1, bad[0]))
    caller = []
    for row in residency.remaps:
        if row["stack"] == "caller":
            caller.append(row)
        elif row["stack"] not in stacks:
            raise MapError("driver_call_remaps: %s runs on %s, which the "
                           "map does not define (%s, %s%s)"
                           % (row["by"], row["stack"], row["stack"],
                              row["stack"], "_top"))
    driver_stacks = mk2_driver_stacks(plan_path) if plan_path else []
    for driver, name, lo, hi in driver_stacks:
        for row in caller:
            hit = sorted(mk2_entries((lo, hi)) & set(row["entries"]))
            if hit:
                raise MapError("%s private stack %s %04Xh-%04Xh lies in "
                               "system entry %d, which %s remaps on the "
                               "caller's stack" % (driver, name, lo, hi - 1,
                                                   hit[0], row["by"]))
    return len(stacks), len(driver_stacks)


# These entries execute across a DAT-bank change.  Their continuations must
# remain in the common code area in both banks; fixed page-copy routines do
# not change banks and are deliberately outside this list.
MK2_COMMON_ENTRIES = (
    "kos_syscall_entry", "kos_dat_restore", "kos_dat_load_working",
    "kos_dat_enter", "kos_dat_gate_suspend", "kos_dat_gate_resume",
    "kos_view_entry", "kos_map_back",
)


def check_mk2_reservations(areas, symbols, values, irq):
    """Validate native allocations and the stacks/reservations they border."""
    def pair(name, base, top):
        if name not in symbols or name + "_top" not in symbols:
            raise MapError("map has no %s/%s_top stack pair" % (name, name))
        if (symbols[name], symbols[name + "_top"]) != (base, top):
            raise MapError("%s stack must be %04Xh-%04Xh (%d bytes)" %
                           (name, base, top, top - base))

    for name in ("kos_gate_stack", "kos_map_stack", "kos_driver_copy_stack",
                 "kos_driver_stack", "irq_isr_stack", "irq_transition_stack"):
        if name not in symbols or name + "_top" not in symbols:
            raise MapError("%s, which the map does not define as a complete stack pair" % name)
        if symbols[name + "_top"] <= symbols[name]:
            raise MapError("%s stack has no positive byte extent" % name)
    for name, size in (("kos_map_stack", 8), ("kos_driver_copy_stack", 18)):
        if symbols[name + "_top"] - symbols[name] != size:
            raise MapError("%s stack size is not %d bytes" % (name, size))
    gate = symbols.get("kos_gate_stack")
    if gate is None or "kos_gate_stack_top" not in symbols:
        raise MapError("map has no kos_gate_stack/kos_gate_stack_top")
    if symbols["kos_gate_stack_top"] - gate != values["KOS_GATE_STACK_SIZE"]:
        raise MapError("gate stack size is not %d bytes" % values["KOS_GATE_STACK_SIZE"])
    pair("kos_driver_stack", values["KOS_DRIVER_STACK_BASE"], values["KOS_DRIVER_STACK_TOP"])
    pair("irq_isr_stack", values["KOS_IRQ_ISR_STACK_BASE"], values["KOS_IRQ_ISR_STACK_TOP"])
    pair("irq_transition_stack", irq["KOS_IRQ_STACK_BASE"], irq["KOS_IRQ_STACK_TOP"])
    code = mk2_area_extent(areas, symbols, ("_COMMON",))
    data = mk2_area_extent(areas, symbols, ("_COMMON_DATA",))
    limit = values["KOS_COMMON_BASE"] + values["KOS_COMMON_CEILING"]
    for label, span in (("common code", code), ("common data", data)):
        if span and span[1] > limit:
            raise MapError("%s overlaps reserved common memory above %04Xh" % (label, limit))
    if code and data and code[0] < data[1] and data[0] < code[1]:
        raise MapError("common code overlaps common data/stack allocation")
    if data is None or not data[0] <= gate < symbols["kos_gate_stack_top"] <= data[1]:
        raise MapError("gate stack is outside common data allocation")
    for name in MK2_COMMON_ENTRIES:
        if name not in symbols or code is None or not code[0] <= symbols[name] < code[1]:
            raise MapError("%s must lie in common code" % name)
    for name in MK2_FIXED_AREAS:
        span = mk2_area_extent(areas, symbols, (name,))
        if span and span[1] > values["KOS_DRIVER_STACK_BASE"]:
            raise MapError("fixed area %s overlaps reserved driver/ISR stacks" % name)
    if symbols.get("irq_vector_page") != irq["KOS_IRQ_VECTOR_BASE"]:
        raise MapError("irq_vector_page is not at %04Xh" % irq["KOS_IRQ_VECTOR_BASE"])
    if symbols.get("kos_dat_state") != values["KOS_DAT_STATE_BASE"]:
        raise MapError("kos_dat_state is not at %04Xh" % values["KOS_DAT_STATE_BASE"])


def check_mk2(map_text, residency, root, objdir=None,
              common_ceiling=0x0C00, plan_path=None, memory_inc=None):
    """The Mk2 layout rules.  Returns a ledger dict; raises MapError."""
    areas, symbols = parse_map(map_text)
    check_symbol_exclusions(symbols)
    regions = residency.regions
    memory_inc = memory_inc or os.path.join(root, "platform/zephyr80mk2/private/memory.inc")
    values = parse_inc(memory_inc)
    irq = parse_inc(os.path.join(os.path.dirname(memory_inc), "irq.inc"))
    check_mk2_reservations(areas, symbols, values, irq)

    def inside(span, region, what, offset=0):
        lo, hi = regions[region]
        lo, hi = lo + offset, hi + offset
        if span is not None and (span[0] < lo or span[1] > hi):
            raise MapError("%s %04Xh-%04Xh outside the %s region "
                           "%04Xh-%04Xh" % (what, span[0], span[1] - 1,
                                            region, lo, hi - 1))

    def kernel_code(addr):
        return (regions["fixed"][0] <= addr < regions["fixed"][1] or
                any(regions["cold"][0] + index * MK2_SET_STRIDE <= addr <
                    regions["cold"][1] + index * MK2_SET_STRIDE
                    for index in range(len(residency.sets))))
    for name in DIAG_BANK7_ROUTINES:
        if name not in symbols:
            raise MapError("map has no diagnostic symbol %s" % name)
        if not kernel_code(symbols[name]):
            raise MapError("diagnostic symbol %s must lie in native fixed/cold code" % name)
    for name, addr in symbols.items():
        if name.startswith("_kos_diag_") and not kernel_code(addr):
            raise MapError("diagnostic symbol %s must lie in native fixed/cold code" % name)

    for name in ("_romfs_read", "_rom_access_copy", "_rom_access_staging", "_vfs_workspace"):
        if name not in symbols or not regions["fixed"][0] <= symbols[name] < regions["fixed"][1]:
            raise MapError("%s must lie in the fixed region" % name)
    staging = symbols["_rom_access_staging"]
    data_span = mk2_area_extent(areas, symbols, ("_DATA",))
    if data_span is None or not data_span[0] <= staging < staging + values["KOS_ROMFS_STAGING_SIZE"] <= data_span[1]:
        raise MapError("ROMFS staging buffer leaves fixed data allocation")
    for name, addr in symbols.items():
        if addr and name in ("_z4_module_boot", "_mod_catalog"):
            raise MapError("embedded catalog symbol %s must not be linked into a native image" % name)
    fixed_span = mk2_area_extent(areas, symbols, MK2_FIXED_AREAS)
    common_span = mk2_area_extent(areas, symbols, MK2_COMMON_AREAS)
    inside(fixed_span, "fixed", "the fixed areas")
    inside(common_span, "common", "the common areas")
    set_spans = []
    for index in range(len(residency.sets)):
        span = mk2_area_extent(areas, symbols, mk2_set_areas(index))
        inside(span, "cold", "cold set %d" % index, index * MK2_SET_STRIDE)
        set_spans.append(span)
    # No set is linked that the residency file does not declare.
    for name in areas:
        match = re.match(r"_COLD(\d+)(_DATA)?$", name)
        if match and int(match.group(1)) >= len(residency.sets):
            raise MapError("area %s names an undeclared cold set" % name)
    # Nothing the nucleus links may lie in the copy windows: every area
    # with bytes, ABS ones included, and every symbol.
    win_lo, win_hi = regions["copy_windows"]
    for name, (addr, size) in sorted(areas.items()):
        if size and addr < win_hi and addr + size > win_lo:
            raise MapError("area %s %04Xh-%04Xh lies in the copy windows"
                           % (name, addr, addr + size - 1))
    for name, addr in sorted(symbols.items()):
        if name.startswith(("s__", "l__")):
            continue
        if win_lo <= addr < win_hi:
            raise MapError("symbol %s at %04Xh lies in the copy windows"
                           % (name, addr))
    common_used = sum(symbols.get("l_" + name, 0)
                      for name in MK2_COMMON_AREAS)
    if common_used > common_ceiling:
        raise MapError("common areas use %d bytes, over the %d-byte "
                       "ceiling" % (common_used, common_ceiling))
    for first, end, header, constant, row in MK2_TABLES:
        if first not in symbols or end not in symbols:
            raise MapError("map has no %s/%s" % (first, end))
        want = c_constant(os.path.join(root, header), constant) * row
        have = symbols[end] - symbols[first]
        if have != want:
            raise MapError("%s is %d bytes; %s %s gives %d"
                           % (first, have, header, constant, want))
    if objdir is not None:
        sizes = rel_area_sizes(objdir)
        listed = set(residency.fixed) | set(residency.cold)
        missing = sorted(set(sizes) - listed)
        if missing:
            raise MapError("unplaced Mk2 objects: %s" % ", ".join(missing))
        absent = sorted(listed - set(sizes))
        if absent:
            raise MapError("placed objects not built: %s"
                           % ", ".join(absent))
        for name in residency.fixed:
            if any(sizes[name].get(area, 0) for area in MK2_COLD_AREAS):
                raise MapError("fixed object %s has cold-area bytes" % name)
        # A cold object's initialized data is copied from _INITIALIZER to
        # _INITIALIZED by the crt0, in the fixed region like every image's.
        for name in residency.cold:
            if any(sizes[name].get(area, 0) for area in MK2_FIXED_AREAS
                   if area not in ("_INITIALIZER", "_INITIALIZED")):
                raise MapError("cold object %s has fixed-area bytes" % name)
    nucleus_stacks, driver_stacks = check_mk2_stacks(symbols, residency,
                                                     plan_path)
    cold_lo, cold_hi = regions["cold"]
    ledger = {
        "nucleus_stacks": nucleus_stacks,
        "driver_stacks": driver_stacks,
        "fixed_end": fixed_span[1] if fixed_span else regions["fixed"][0],
        "fixed_room": regions["fixed"][1] - (fixed_span[1] if fixed_span
                                             else regions["fixed"][0]),
        "set_room": [cold_hi - ((span[1] & 0xFFFF) if span else cold_lo)
                     for span in set_spans],
        "set_end": [(span[1] & 0xFFFF) if span else cold_lo
                    for span in set_spans],
        "common_used": common_used,
        "common_ceiling": common_ceiling,
    }
    ledger["cold_end"] = ledger["set_end"][0]
    ledger["cold_room"] = ledger["set_room"][0]
    return ledger


def mk2_main(args):
    """mapcheck.py mk2 --cold-stems <residency-mk2.json>
    mapcheck.py mk2 --link <residency-mk2.json> <memory.inc> <objdir>
                <outdir> <veneers.asm>
    mapcheck.py mk2 <map> <residency-mk2.json> <memory.inc>
                [--objdir DIR]
                [--drivers drivers.plan.json]"""
    try:
        if len(args) == 2 and args[0] == "--cold-stems":
            print("\n".join(load_mk2_residency(args[1]).cold))
            return 0
        if len(args) == 6 and args[0] == "--link":
            residency = load_mk2_residency(args[1])
            first = parse_inc(args[2]).get("KOS_COLD_FIRST_PAGE")
            if first is None:
                raise MapError("%s defines no KOS_COLD_FIRST_PAGE" % args[2])
            veneers = mk2_cold_link(residency, args[3], args[4])
            with open(args[5], "w") as handle:
                handle.write(mk2_veneer_asm(veneers, first))
            print("mapcheck: mk2 link: %d objects, %d veneers"
                  % (len(os.listdir(args[4])), len(veneers)))
            return 0
    except MapError as exc:
        print("mapcheck: %s" % exc, file=sys.stderr)
        return 1
    options = {}
    for flag in ("--objdir", "--drivers"):
        if flag in args:
            at = args.index(flag)
            options[flag] = args[at + 1]
            del args[at:at + 2]
    if len(args) != 3:
        print(mk2_main.__doc__, file=sys.stderr)
        return 2
    map_path, residency_path, memory_inc = args
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    try:
        residency = load_mk2_residency(residency_path)
        values = parse_inc(memory_inc)
        ceiling = values.get("KOS_COMMON_CEILING", 0x0C00)
        ledger = check_mk2(open(map_path).read(), residency, root,
                           options.get("--objdir"), ceiling,
                           options.get("--drivers"), memory_inc)
    except MapError as exc:
        print("mapcheck: %s" % exc, file=sys.stderr)
        return 1
    sets = " | ".join("set %d end %04Xh room %d" % (index, end, room)
                      for index, (end, room) in enumerate(
                          zip(ledger["set_end"], ledger["set_room"])))
    print("mapcheck: mk2 OK | fixed end %04Xh room %d | %s | common %d "
          "of %d | stacks %d nucleus, %d driver"
          % (ledger["fixed_end"], ledger["fixed_room"], sets,
             ledger["common_used"], ledger["common_ceiling"],
             ledger["nucleus_stacks"], ledger["driver_stacks"]))
    return 0


def main(argv):
    if len(argv) >= 2 and argv[1] == "mk2":
        return mk2_main(argv[2:])
    print(mk2_main.__doc__, file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
