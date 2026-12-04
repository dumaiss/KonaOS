#!/usr/bin/env python3
"""KonaOS native Mk2 ROM image packer and layout validator.

Usage:
    pack_image.py [--board mk2] <image.ihx> <image.map>
                  <recovery.romfs> <out.bin> <memory.inc>

The 512 KiB image contains 64 physical 8 KiB ROM pages. Reset/vectors occupy
page 00h, fixed nucleus code pages 01h-02h, cold sets pages 03h-06h and common
code page 07h. Copy-window logical addresses A000h-DFFFh are never linked.
ROMFS logical byte L occupies page 08h+L/2000h at offset L%2000h, through
page 2Bh; unused image bytes are FFh. Region, reset, RST 30h target/stub and
IM2/FF-vector guard checks run before writing the output.
"""

import json
import re
import sys
import hashlib
from pathlib import Path

TOOLS_DIR = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS_DIR))
from ihx import (LayoutError, MEM_TOP, parse_ihx,  # noqa: E402
                 parse_map_symbols)

FILL = 0xFF

# ROMFS recovery-store geometry (defaults; overridden from memory.inc).
ROMFS_HEADER_SIZE = 16  # tools/romfspack.py owns full content validation

COMMON_BASE = 0xE000
COMMON_CODE_END = 0xFD00
# Architectural ceiling on the packed `_COMMON` + `_COMMON_DATA` run
# (architecture 9).  The generated memory include overrides
# it; this literal only seeds the synthetic host path.
COMMON_CEILING = 0x0C00
IRQ_VECTOR_BASE = 0xFD00

RST30_VECTOR = 0x0030

# Budget ledger formats (tools/modpack.py prints the identical lines; a
# host test pins the two against each other and against the linked map).
# Architecture 9: nucleus fixed (required, overflow, stacks, room),
# nucleus cold, the two bank-6 driver tiers and the
# common line for the permanently mapped window.
DRIVER_HOT_LEDGER_LINE = "driver hot: %d bytes of %d"
DRIVER_BOOT_LEDGER_LINE = "driver boot/bulk: %d bytes of %d"
DRIVER_MAPPED_LEDGER_LINE = "driver mapped: %d bytes of %d"


def verify_rst30_stub(mem, symbols):
    """Verify the page-zero vector: exactly JP kos_syscall_entry at 0030h."""
    vector = symbols.get("_kos_rst30_vector")
    if vector != RST30_VECTOR:
        raise LayoutError(
            "_kos_rst30_vector is at %04Xh, expected %04Xh"
            % (vector if vector is not None else -1, RST30_VECTOR)
        )
    target = symbols.get("kos_syscall_entry")
    if target is None:
        raise LayoutError("map has no symbol kos_syscall_entry")
    expected = bytes((0xC3, target & 0xFF, (target >> 8) & 0xFF))
    for i, byte in enumerate(expected):
        addr = RST30_VECTOR + i
        if mem.get(addr, FILL) != byte:
            raise LayoutError(
                "RST 30h vector byte at %04Xh is %02Xh, expected %02Xh "
                "(JP kos_syscall_entry)" % (addr, mem.get(addr, FILL), byte)
            )


def verify_im2_guard(mem, symbols):
    """FDFFh/FE00h must encode the linked irq_ff_unexpected address."""
    if symbols.get("irq_vector_page") != IRQ_VECTOR_BASE:
        raise LayoutError("irq_vector_page is not at FD00h")
    if symbols.get("irq_vector_guard") != 0xFE00:
        raise LayoutError("irq_vector_guard is not at FE00h")
    target = symbols.get("irq_ff_unexpected")
    if target is None:
        raise LayoutError("map has no symbol irq_ff_unexpected")
    actual = mem.get(0xFDFF, FILL) | (mem.get(0xFE00, FILL) << 8)
    if actual != target:
        raise LayoutError("word_at(FDFFh) is %04Xh, expected irq_ff_unexpected %04Xh"
                          % (actual, target))


def common_usage(symbols):
    """(code, data, used, capacity) bytes of packed permanent common memory.

    The two `l__` area sizes are the linked `_COMMON` and `_COMMON_DATA`
    run; the fixed absolute reservations above it are declared separately
    (docs/memory.md section 4).  Returns None when the map does not carry
    them (synthetic host maps)."""
    base = symbols.get("s__COMMON")
    code = symbols.get("l__COMMON")
    data = symbols.get("l__COMMON_DATA")
    if base is None or code is None or data is None:
        return None
    capacity = COMMON_CODE_END - COMMON_BASE
    if code + data > capacity:
        raise LayoutError(
            "packed common memory is %d bytes, over the %d-byte window "
            "%04Xh-%04Xh" % (code + data, capacity, COMMON_BASE,
                             COMMON_CODE_END - 1))
    limit = COMMON_CEILING
    if code + data > limit:
        raise LayoutError(
            "packed common memory is %d bytes, over the %d-byte ceiling"
            % (code + data, limit))
    return code, data, code + data, capacity


def common_symbol_ledger(map_text):
    """Attribute each common byte to its linked object and symbol interval.

    Relocatable objects appear in link order in the map's Files Linked
    section.  Their area sizes preserve boundaries absent from the global
    symbol table (including unlabelled prefixes and zero-byte end labels).
    Aliases at one address share one interval, counted once.
    """
    symbols = parse_map_symbols(map_text)
    objects = re.findall(r"^(.+\.rel)\s+\[\s*\S+\s*\]\s*$",
                         map_text, re.MULTILINE)
    positions = {area: symbols["s_" + area]
                 for area in ("_COMMON", "_COMMON_DATA")}
    rows = []
    for filename in objects:
        area, size, names = None, 0, {}

        def emit():
            if area not in positions or not size:
                return
            base = positions[area]
            names.setdefault(0, [])
            starts = sorted(names)
            for index, offset in enumerate(starts):
                end = starts[index + 1] if index + 1 < len(starts) else size
                if offset > size or end > size:
                    raise LayoutError("%s symbol leaves %s" % (filename, area))
                rows.append(dict(area=area, address=base + offset,
                                 bytes=end - offset, object=filename,
                                 symbols=sorted(names[offset])))
            positions[area] += size

        for line in Path(filename).read_text().splitlines():
            match = re.match(r"A (\S+) size ([0-9A-Fa-f]+) ", line)
            if match:
                emit()
                area, size, names = match[1], int(match[2], 16), {}
            elif area in positions:
                match = re.match(r"S (\S+) Def([0-9A-Fa-f]+)$", line)
                if match:
                    names.setdefault(int(match[2], 16), []).append(match[1])
        emit()
    for area, end in positions.items():
        if end != symbols["s_" + area] + symbols["l_" + area]:
            raise LayoutError("common ledger object sizes disagree with %s" % area)
    return rows


def load_driver_plan(build_dir):
    """The bank-6 driver set's ledger from <build_dir>/modules/
    drivers.plan.json (tools/modpack.py drivers), or None for a
    synthetic build without one (the driver ledger then reports zeros)."""
    if build_dir is None:
        return None
    path = Path(build_dir) / "modules" / "drivers.plan.json"
    if not path.exists():
        return None
    with open(path) as handle:
        plan = json.load(handle)
    nucleus = plan.get("nucleus", {})
    for field in ("driver_hot_bytes", "driver_hot_capacity_bytes",
                  "driver_boot_bytes", "driver_boot_capacity_bytes"):
        if field not in nucleus:
            raise LayoutError("%s is missing %s" % (path, field))
    return plan


def _z80_length_table():
    """Primary opcode lengths shared with tests/ledger_copy_residency.py.

    Its native instruction trace resolves prefixes and indexed displacement
    bytes separately, using this table and _INDEX_DISPLACEMENT.
    """
    lengths = bytearray(1 for _ in range(256))
    for op in (0x01, 0x11, 0x21, 0x31, 0x22, 0x2A, 0x32, 0x3A,
               0xC2, 0xC3, 0xC4, 0xCA, 0xCC, 0xCD, 0xD2, 0xD4, 0xDA,
               0xDC, 0xE2, 0xE4, 0xEA, 0xEC, 0xF2, 0xF4, 0xFA, 0xFC):
        lengths[op] = 3
    for op in (0x06, 0x0E, 0x16, 0x1E, 0x26, 0x2E, 0x36, 0x3E,
               0x10, 0x18, 0x20, 0x28, 0x30, 0x38,
               0xC6, 0xCE, 0xD3, 0xD6, 0xDB, 0xDE, 0xE6, 0xEE,
               0xF6, 0xFE):
        lengths[op] = 2
    return bytes(lengths)


_Z80_LENGTH = _z80_length_table()

# Opcodes whose (HL) operand becomes (IX/IY+d) under a DD/FD prefix: the
# encoded instruction grows by the displacement byte.
_INDEX_DISPLACEMENT = frozenset(
    [0x34, 0x35, 0x36, 0x46, 0x4E, 0x56, 0x5E, 0x66, 0x6E, 0x7E,
     0x86, 0x8E, 0x96, 0x9E, 0xA6, 0xAE, 0xB6, 0xBE] +
    list(range(0x70, 0x78)))


# --- Zephyr-80 Mk2 (architecture 2.7.5, 2.7.6) ------------------------------
#
#   ROM page L, L = 00h-07h   the linked image's logical page L: 00h the
#                             reset and boot view, 01h-04h the nucleus
#                             pages (the fixed region and cold set 0),
#                             07h the common page
#   ROM pages 05h-06h         cold set 1, linked at 16000h-19FFFh (logical
#                             6000h-9FFFh); the bootstrap copies 01h-07h
#                             to SRAM
#   ROM page KOS_ROMFS_FIRST_PAGE on   the recovery store, logical byte L
#                             at page first + L / 2000h, offset L % 2000h
#
# The linked image's first 64 KiB may hold bytes only in the boot view's
# page 0, the nucleus pages and the common page: never in logical pages
# 5-6, the copy windows, whose ROM pages hold cold set 1.  Every other
# byte is FFh.

MK2_PAGE = 0x2000


def mk2_layout(memory_inc):
    values = {}
    for line in Path(memory_inc).read_text().splitlines():
        match = re.match(r"\s*([A-Za-z_]\w*)\s*=\s*(0[xX][0-9a-fA-F]+|\d+)",
                         line.split(";")[0])
        if match:
            values[match.group(1)] = int(match.group(2), 0)
    for name in ("KOS_ROM_IMAGE_SIZE", "KOS_ROM_IMAGE_PAGES",
                 "KOS_ROMFS_FIRST_PAGE", "KOS_ROMFS_PAGE_COUNT",
                 "KOS_ROMFS_WINDOW_SIZE", "KOS_ROMFS_CAPACITY",
                 "KOS_NUCLEUS_FIRST_ENTRY", "KOS_NUCLEUS_ENTRIES",
                 "KOS_DAT_COPY_SRC_ENTRY", "KOS_DAT_COPY_DST_ENTRY",
                 "KOS_COLD_SETS", "KOS_COLD_FIRST_ENTRY",
                 "KOS_COLD_FIRST_ROM_PAGE"):
        if name not in values:
            raise LayoutError("%s defines no %s" % (memory_inc, name))
    return values


def pack_mk2(ihx_text, map_text, romfs, memory_inc):
    """The Mk2 512 KiB image and its layout facts (a dict)."""
    lay = mk2_layout(memory_inc)
    if lay["KOS_ROMFS_WINDOW_SIZE"] != MK2_PAGE:
        raise LayoutError("the Mk2 store window is one 8 KiB page")
    sets = lay["KOS_COLD_SETS"]
    mem = parse_ihx(ihx_text, top=sets * 0x10000)
    symbols = parse_map_symbols(map_text)
    verify_rst30_stub(mem, symbols)
    verify_im2_guard(mem, symbols)
    if mem.get(0) != 0xF3:
        raise LayoutError("reset vector must begin with DI")
    if symbols.get("_kos_rst30_end") != RST30_VECTOR + 3:
        raise LayoutError("RST 30h vector must be exactly 3 bytes")
    loaded = {0, lay["KOS_DAT_COPY_DST_ENTRY"] + 1}
    loaded |= set(range(lay["KOS_NUCLEUS_FIRST_ENTRY"],
                        lay["KOS_NUCLEUS_FIRST_ENTRY"] +
                        lay["KOS_NUCLEUS_ENTRIES"]))
    # Cold set n >= 1 links at n * 10000h + its logical address in the
    # cold entries; its ROM pages follow set 0's.
    cold = lay["KOS_COLD_FIRST_ENTRY"]
    image = bytearray(b"\xFF" * lay["KOS_ROM_IMAGE_SIZE"])
    rom_pages = set()
    for addr in sorted(mem):
        index, logical = addr >> 16, addr & 0xFFFF
        page = logical // MK2_PAGE
        if index == 0:
            if page not in loaded:
                raise LayoutError("linked byte at %04Xh in logical page %d, "
                                  "which the image does not load"
                                  % (addr, page))
            rom = addr
        else:
            if page not in (cold, cold + 1):
                raise LayoutError("cold set %d byte at %05Xh outside the "
                                  "cold entries" % (index, addr))
            rom = (lay["KOS_COLD_FIRST_ROM_PAGE"] + 2 * index +
                   page - cold) * MK2_PAGE + (logical % MK2_PAGE)
        rom_pages.add(rom // MK2_PAGE)
        image[rom] = mem[addr]
    if max(rom_pages) >= lay["KOS_ROM_IMAGE_PAGES"]:
        raise LayoutError("the linked image reaches ROM page %02Xh, past "
                          "its %d pages" % (max(rom_pages),
                                            lay["KOS_ROM_IMAGE_PAGES"]))
    for index in range(1, sets):
        first = lay["KOS_COLD_FIRST_ROM_PAGE"] + 2 * index
        if first < lay["KOS_DAT_COPY_SRC_ENTRY"] or \
                first + 1 > lay["KOS_DAT_COPY_DST_ENTRY"]:
            raise LayoutError("cold set %d's ROM pages %02Xh-%02Xh are "
                              "not the copy windows' free pages"
                              % (index, first, first + 1))
    if not romfs:
        raise LayoutError("recovery.romfs is empty")
    if len(romfs) < ROMFS_HEADER_SIZE:
        raise LayoutError("recovery.romfs is %d bytes, shorter than a ROMFS header" % len(romfs))
    capacity = lay["KOS_ROMFS_CAPACITY"]
    if capacity != lay["KOS_ROMFS_PAGE_COUNT"] * MK2_PAGE:
        raise LayoutError("store capacity is not its pages")
    first = lay["KOS_ROMFS_FIRST_PAGE"] * MK2_PAGE
    if lay["KOS_ROMFS_FIRST_PAGE"] < lay["KOS_ROM_IMAGE_PAGES"] or \
            first + capacity > len(image):
        raise LayoutError("store pages overlap the image or leave the ROM")
    if len(romfs) > capacity:
        raise LayoutError("recovery store is %d bytes, capacity %d"
                          % (len(romfs), capacity))
    image[first:first + len(romfs)] = romfs
    return bytes(image), {
        "image_bytes": len(mem),
        "romfs_bytes": len(romfs),
        "romfs_first_page": lay["KOS_ROMFS_FIRST_PAGE"],
        "romfs_last_page": lay["KOS_ROMFS_FIRST_PAGE"] +
        max(0, len(romfs) - 1) // MK2_PAGE,
        "romfs_capacity": capacity,
    }


def main_mk2(argv):
    """pack_image.py --board mk2 <ihx> <map> <recovery.romfs> <out.bin>
    <memory.inc>"""
    if len(argv) != 5:
        print(main_mk2.__doc__, file=sys.stderr)
        return 2
    ihx_path, map_path, romfs_path, out_path, memory_inc = argv
    try:
        image, facts = pack_mk2(Path(ihx_path).read_text(),
                                Path(map_path).read_text(),
                                Path(romfs_path).read_bytes(), memory_inc)
        ledger = common_symbol_ledger(Path(map_path).read_text())
    except LayoutError as exc:
        print("pack_image.py: layout error: %s" % exc, file=sys.stderr)
        return 1
    Path(out_path).write_bytes(image)
    Path(out_path).with_suffix(".common.json").write_text(
        json.dumps(ledger, indent=2) + "\n")
    print("pack_image.py: mk2 %d bytes, sha256 %s"
          % (len(image), hashlib.sha256(image).hexdigest()))
    print("pack_image.py: mk2 romfs %d bytes in ROM pages %02Xh-%02Xh "
          "(capacity %d)" % (facts["romfs_bytes"], facts["romfs_first_page"],
                             facts["romfs_last_page"],
                             facts["romfs_capacity"]))
    for row in ledger:
        print("common-symbol: %s %04Xh +%d %s %s" % (
            row["area"], row["address"], row["bytes"],
            Path(row["object"]).stem,
            ",".join(row["symbols"]) or "<unlabelled prefix>"))
    return 0


def main(argv):
    if len(argv) >= 3 and argv[1:3] == ["--board", "mk2"]:
        return main_mk2(argv[3:])
    return main_mk2(argv[1:])


if __name__ == "__main__":
    sys.exit(main(sys.argv))
