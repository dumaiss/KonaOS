#!/usr/bin/env python3
"""Shared linked-map parsing and nucleus layout checks used by kernelplace."""

import os
import re
from pathlib import Path

def parse_inc(path):
    """Return numeric NAME = value declarations from path as a new dict.

    Read text, strip semicolon comments, accept decimal/0x whole-line assignments.
    Later values win. OSError/ValueError (e.g. base-0 leading zero) propagate;
    no expression evaluation or required-name validation. No writes."""
    values = {}
    for line in Path(path).read_text().splitlines():
        line = line.split(";")[0].strip()
        match = re.match(r"([A-Za-z_]\w*)\s+=\s+(0[xX][0-9a-fA-F]+|\d+)$", line)
        if match:
            values[match.group(1)] = int(match.group(2), 0)
    return values


def parse_memory_inc(path):
    """Return parse_inc(path)'s numeric declarations without further validation."""
    return parse_inc(path)


# Nucleus sections that must fit below the driver and ISR stacks.
FIXED_AREAS = ("_CODE", "_HOME", "_INITIALIZER", "_GSINIT", "_GSFINAL",
               "_DATA", "_INITIALIZED")

PRODUCTION_FORBIDDEN = (
    "_kos_cold_reset", "kos_cold_call", "_sr_link_gate",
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

# Device-only symbols must belong to a checked driver contribution.
STATIC_SIO_PREFIXES = ("_sio_", "_sio0b_", "_sio_driver")
STATIC_IOC_PREFIXES = ("_ioc_",)
STATIC_HID_PREFIXES = ("_hid_",)
STATIC_V9958_PREFIXES = ("_v9958_",)

# Diagnostic bodies require system-bank CODE.
DIAG_BANK7_ROUTINES = (
    "_kos_diag_mem_read",
    "_kos_diag_mem_write",
    "_kos_diag_io_in",
    "_kos_diag_io_out",
    "_kos_diag_system_info",
    "_kos_diag_hw_in",
    "_kos_diag_hw_out",
    "_kos_syscall_success",
    "_kos_syscall_error",
    "_kos_syscall_block_ok",
)


class MapError(Exception):
    """The linked map violates the KonaOS memory contract."""


def parse_map(text):
    """Return fresh (area_name:(address,size),symbol_name:address) maps from text.

    Borrowed sdldz80 wide-map text is unchanged. Ignore .ABS. area summaries and
    unmatched lines; repeated names keep last values. Address units include high
    16-bit placement identity. No completeness checks or file access."""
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


def check_symbol_exclusions(symbols, production=False, *, located_drivers=()):
    """Return None or raise MapError for forbidden nonzero linked symbols.

    symbols is borrowed name/address map; production defaults false. When true,
    check acceptance prefixes first. Device-only prefixes require an object
    verified by the placement checker to reside in a separate driver zone.
    Zero addresses are skipped. Traversal retains input order; no state mutation.
    Algorithm:
        Apply optional production-only exclusion pass, then unconditional static-
        driver pass. Stop at the first matching prefix without rewriting the map;
        failure has no resource or filesystem cleanup."""
    # Phase 1: Reject production-only acceptance artifacts, ignoring zero symbols.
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

    # Phase 2: Independently reject embedded device drivers in every image.
    for name, addr in symbols.items():
        if addr == 0 or name in located_drivers:
            continue
        for prefixes, what in (
                (STATIC_SIO_PREFIXES, "SIO"),
                (STATIC_IOC_PREFIXES, "IOC"),
                (STATIC_HID_PREFIXES, "HID"),
                (STATIC_V9958_PREFIXES, "V9958")):
            if name.startswith(prefixes):
                raise MapError(
                    "static %s symbol %s at %04Xh must not be linked; the "
                    "driver must occupy a declared driver contribution"
                    % (what, name, addr))


# The asm-sized tables of kernel/memory/{mapping,view_ops}.asm against
# the C constants that size their users: (first symbol, end symbol,
# header, constant, bytes per row).
SYSTEM_TABLES = (
    ("_kos_dat_images", "_kos_dat_images_end", "kernel/include/process.h",
     "PROCESS_TABLE_SIZE", 8),
    ("kos_dat_gate_shadow", "kos_dat_gate_shadow_end", "abi/kos/process.h",
     "KOS_EXEC_MAX_DEPTH", 12),
    ("_kos_views", "_kos_views_end", "kernel/memory/view.h",
     "KOS_VIEW_MAX", 13),
    ("_kos_zone_state", "_kos_zone_state_end", "kernel/include/process.h",
     "PROCESS_TABLE_SIZE", 8),
    ("_kos_acts", "_kos_acts_end", "kernel/memory/view.h",
     "KOS_ACT_MAX", 4),
)


def c_constant(path, name):
    """Return first simple #define name integer from path, stripping u/U suffix.

    Pattern captures one word, not a C expression; int(base0) ValueError can
    propagate. Missing match raises MapError; OSError propagates. No writes."""
    with open(path) as handle:
        for line in handle:
            match = re.match(r"\s*#\s*define\s+%s\s+(\w+)" % name, line)
            if match:
                return int(match.group(1).rstrip("uU"), 0)
    raise MapError("%s defines no %s" % (path, name))


def area_extent(areas, symbols, names):
    """Return lowest start/highest exclusive end of nonempty names, or None.

    Borrow areas/symbols/names. Prefer s_/l_ map symbols, falling back to area
    summary. Do not require adjacency or detect internal overlap; no mutation."""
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
SYSTEM_STACK_TOP_SUFFIX = "_stack_top"


def stack_ranges(symbols):
    """Return fresh base-name:(base,exclusive_top) map of positive stack pairs.

    Borrow symbols; recognize *_stack_top with matching name minus _top. Missing
    or nonpositive pairs are ignored, not rejected; no mutation."""
    stacks = {}
    for name, top in symbols.items():
        if name.endswith(SYSTEM_STACK_TOP_SUFFIX):
            base = name[:-len("_top")]
            if base in symbols and top > symbols[base]:
                stacks[base] = (symbols[base], top)
    return stacks


# These entries execute across a DAT-bank change.  Their continuations must
# remain in the common code area in both banks; fixed page-copy routines do
# not change banks and are deliberately outside this list.
SYSTEM_COMMON_ENTRIES = (
    "kos_syscall_entry", "kos_dat_restore", "kos_dat_load_working",
    "kos_dat_enter", "kos_dat_gate_suspend", "kos_dat_gate_resume",
    "kos_view_entry", "kos_map_back",
)


def check_reservations(areas, symbols, values, irq):
    """Validate borrowed map allocations against memory/IRQ declarations.

    areas/symbols are parsed maps; values/irq are numeric include dicts. Return
    None or raise MapError for stack pairs/lengths/positions, common ceiling/data
    ownership, mapping continuations, fixed-stack collisions or vector/DAT-state
    addresses. Missing declaration keys can raise KeyError. No input mutation.
    This checks linked geometry, not measured stack-depth sufficiency.

    Algorithm:
        Require complete positive stack pairs and exact scratch/gate/fixed stack
        geometry. Bound/disjoin common areas and retain gate stack/continuations
        in their allocations. Check fixed areas below stacks, then vector/DAT
        state addresses. No mutation or stack-depth measurement."""
    def pair(name, base, top):
        """Require captured symbols name/name_top to equal supplied base/top exactly.

        Return None or raise MapError; base/top are logical byte bounds and no map
        or declaration is modified."""
        if name not in symbols or name + "_top" not in symbols:
            raise MapError("map has no %s/%s_top stack pair" % (name, name))
        if (symbols[name], symbols[name + "_top"]) != (base, top):
            raise MapError("%s stack must be %04Xh-%04Xh (%d bytes)" %
                           (name, base, top, top - base))

    # Phase 1: Require complete stacks and exact declared scratch/stack geometry.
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
    # Phase 2: Bound common allocations and retain gate/transition continuations.
    code = area_extent(areas, symbols, ("_COMMON",))
    data = area_extent(areas, symbols, ("_COMMON_DATA",))
    limit = values["KOS_COMMON_BASE"] + values["KOS_COMMON_CEILING"]
    for label, span in (("common code", code), ("common data", data)):
        if span and span[0] < values["KOS_COMMON_BASE"]:
            raise MapError("%s starts below the common region" % label)
        if span and span[1] > limit:
            raise MapError("%s overlaps reserved common memory above %04Xh" % (label, limit))
    if code and data and code[0] < data[1] and data[0] < code[1]:
        raise MapError("common code overlaps common data/stack allocation")
    if data is None or not data[0] <= gate < symbols["kos_gate_stack_top"] <= data[1]:
        raise MapError("gate stack is outside common data allocation")
    for name in SYSTEM_COMMON_ENTRIES:
        if name not in symbols or code is None or not code[0] <= symbols[name] < code[1]:
            raise MapError("%s must lie in common code" % name)
    # Phase 3: Separate fixed code from stacks and verify absolute vector/state locations.
    for name in FIXED_AREAS:
        span = area_extent(areas, symbols, (name,))
        if span and span[1] > values["KOS_DRIVER_STACK_BASE"]:
            raise MapError("fixed area %s overlaps reserved driver/ISR stacks" % name)
    if symbols.get("irq_vector_page") != irq["KOS_IRQ_VECTOR_BASE"]:
        raise MapError("irq_vector_page is not at %04Xh" % irq["KOS_IRQ_VECTOR_BASE"])
    if symbols.get("kos_dat_state") != values["KOS_DAT_STATE_BASE"]:
        raise MapError("kos_dat_state is not at %04Xh" % values["KOS_DAT_STATE_BASE"])


def check_table_sizes(symbols, root):
    """Reconcile the linked application DAT, view and activation table widths."""
    for first, end, header, constant, row in SYSTEM_TABLES:
        if first not in symbols or end not in symbols:
            raise MapError("map has no %s/%s" % (first, end))
        want = c_constant(os.path.join(root, header), constant) * row
        have = symbols[end] - symbols[first]
        if have != want:
            raise MapError("%s is %d bytes; %s %s gives %d"
                           % (first, have, header, constant, want))
