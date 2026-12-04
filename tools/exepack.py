#!/usr/bin/env python3
"""Pack, validate and inspect native format4 executables.

The 40-byte KEX2 header carries ABI2, board1, primary image geometry,
four zone bytes, stack_top and a reserved word. Sixteen-byte segment rows
name CODE/DATA objects, their zone, payload, link base and zero flags.
Checks mirror kernel/process/exec.c in validation order.

Usage:
    exepack.py pack MANIFEST OUTPUT [--objdir DIR] [--report FILE] [--board mk2]
    exepack.py validate IMAGE [--board mk2]
    exepack.py dump IMAGE [--board mk2]
    exepack.py get MANIFEST image_size|bss_size|stack_size [--board mk2]
    exepack.py zones SPEC HEADER [--overlays SPEC] [--datasegs SPEC]

Manifest format is exe-v2. Primary bytes come from linked IHX/map inputs;
CODE and bound DATA segments come from linked areas, unbound DATA blobs
from payload files. Named segment/zone declarations govern placement.
"""

import argparse
import hashlib
import json
import re
import sys
from pathlib import Path

TOOLS_DIR = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS_DIR))
import ihx  # noqa: E402  (parse_ihx, parse_map_symbols)

MAGIC = b"KEX2"
FLAGS_NONE = 0
# The header's board field (formats/include/exe.h EXE_BOARD_*).
BOARDS = {"mk2": 1}
BOARD_NAMES = {value: name for name, value in BOARDS.items()}
SEGMENT_ENTRY_SIZE = 16
LOAD_BASE = 0x0100
STACK_TOP = 0xE000
MIN_STACK_SIZE = 2
SYSCALL_WINDOW_END = 0x2000
IMAGE_FILL = 0x00
SEG_SLOT_SIZE = 0x2000
# Data zones (formats/include/exe.h): one header byte per zone id 1..4,
# bits 0-2 the first logical page, 3-5 the page count, 6-7 the use.
ZONES_MAX = 4
ZONE_PAGES = 6                  # logical pages 1..6 may hold a zone
ZONE_USE_DATA = 1
MAX_SEGMENTS = 8
# The Zephyr-80 Mk2 container (formats/include/exe.h EXE_MK2_*): format 4,
# ABI 2, a 40-byte header ending in stack_top and a reserved word, rows
# with a zone byte and a link base; CODE segments in CODE zones.
MK2_FORMAT_VERSION = 4
MK2_ABI_VERSION = 2
MK2_HEADER_SIZE = 40
ZONE_USE_CODE = 2
ZONE_USES = {"data": ZONE_USE_DATA, "code": ZONE_USE_CODE}
SEG_MAX_BYTES = 0xFFFF
MAX_SEGMENT_PAGES = 128
PAYLOAD_ALIGN = 4
U32_MAX = 0xFFFFFFFF

KIND_DATA = 2
KIND_CODE = 3                   # Mk2 only


# Result codes: kept value-identical with formats/include/exe.h; the
# host parity test cross-checks the two so they cannot drift.
RESULT_CODES = (
    ("EXE_EXEC_OK", 0),
    ("EXE_EXEC_ERR_ARG", -0x21),
    ("EXE_EXEC_ERR_ROMFS", -0x22),
    ("EXE_EXEC_ERR_TYPE", -0x23),
    ("EXE_EXEC_ERR_NOSPACE", -0x24),
    ("EXE_EXEC_ERR_READ", -0x25),
    ("EXE_EXEC_ERR_MAGIC", -0x31),
    ("EXE_EXEC_ERR_FORMAT", -0x32),
    ("EXE_EXEC_ERR_ABI", -0x33),
    ("EXE_EXEC_ERR_FLAGS", -0x34),
    ("EXE_EXEC_ERR_BOARD", -0x35),
    ("EXE_EXEC_ERR_HEADER", -0x36),
    ("EXE_EXEC_ERR_IMAGE", -0x38),
    ("EXE_EXEC_ERR_FILESIZE", -0x39),
    ("EXE_EXEC_ERR_ENTRY", -0x3A),
    ("EXE_EXEC_ERR_STACK", -0x3B),
    ("EXE_EXEC_ERR_IMAGE_END", -0x3C),
    ("EXE_EXEC_ERR_BSS_END", -0x3D),
    ("EXE_EXEC_ERR_COLLISION", -0x3E),
    ("EXE_EXEC_ERR_SEG_SLOTS", -0x3F),
    ("EXE_EXEC_ERR_SEG_TABLE", -0x40),
    ("EXE_EXEC_ERR_SEGMENT", -0x41),
    ("EXE_EXEC_ERR_SEG_KIND", -0x42),
    ("EXE_EXEC_ERR_ZONE", -0x43),
)
CODE_BY_NAME = dict(RESULT_CODES)

MANIFEST_KEYS = {
    "format", "name", "input", "map", "entry", "entry_offset",
    "image_size", "bss_size", "stack_size", "scratch", "segments",
    "placement", "zones", "stack_top",
}
ZONE_MANIFEST_KEYS = {"id", "name", "first", "pages", "use"}
# A Zephyr-80 Mk2 row: a CODE or bound DATA segment names its linked area
# pair and its zone id; a blob names its payload file.
MK2_SEGMENT_MANIFEST_KEYS = {"id", "kind", "name", "zone", "input", "area",
                             "bss_area", "bss_size"}


class ExeError(Exception):
    """A EXE image or build violates the v2 contract.

    Carries the boundary name (a EXE_EXEC_ERR_* key) so the packer, the
    validator, and the target tests all report the same reason.
    """

    def __init__(self, code, message):
        super().__init__(message)
        self.code = code


def segment_slots(image_size, bss_size):
    """Whole 8-KiB slots one segment's image + BSS occupies."""
    total = image_size + bss_size
    return (total + SEG_SLOT_SIZE - 1) // SEG_SLOT_SIZE


def align(value, boundary):
    return (value + boundary - 1) // boundary * boundary


# --- header construction / parsing ---------------------------------------

def build_header(fields):
    """Serialize raw native header fields to 40 bytes without validation."""
    header = bytearray()
    header += fields["magic"]
    header.append(fields["format_version"] & 0xFF)
    header.append(fields["abi_version"] & 0xFF)
    header.append(fields["flags"] & 0xFF)
    header.append(fields["board"] & 0xFF)
    header += (fields["header_size"] & 0xFFFF).to_bytes(2, "little")
    header.append(fields["segment_count"] & 0xFF)
    header.append(fields["total_segment_pages"] & 0xFF)
    header += (fields["image_size"] & 0xFFFF).to_bytes(2, "little")
    header += (fields["bss_size"] & 0xFFFF).to_bytes(2, "little")
    header += (fields["entry_offset"] & 0xFFFF).to_bytes(2, "little")
    header += (fields["stack_size"] & 0xFFFF).to_bytes(2, "little")
    header += (fields["segment_table_offset"] & U32_MAX).to_bytes(4, "little")
    header += (fields["primary_payload_offset"] & U32_MAX).to_bytes(4,
                                                                    "little")
    header += (fields["file_size"] & U32_MAX).to_bytes(4, "little")
    header += bytes(fields["zones"])
    header += (fields["stack_top"] & 0xFFFF).to_bytes(2, "little")
    header += (fields["reserved"] & 0xFFFF).to_bytes(2, "little")
    assert len(header) == MK2_HEADER_SIZE
    return bytes(header)


def build_segment_row(row):
    """Serialize raw native segment fields to 16 bytes."""
    data = bytearray()
    data.append(row["id"] & 0xFF)
    data.append(row["kind"] & 0xFF)
    data += (row["image_size"] & 0xFFFF).to_bytes(2, "little")
    data += (row["bss_size"] & 0xFFFF).to_bytes(2, "little")
    data.append(row["zone"] & 0xFF)
    data.append(row["flags"] & 0xFF)
    data += (row["payload_offset"] & U32_MAX).to_bytes(4, "little")
    data += (row["link_base"] & 0xFFFF).to_bytes(2, "little")
    data += (row["reserved"] & 0xFFFF).to_bytes(2, "little")
    return bytes(data)


def base_fields_mk2():
    """A minimal native field set (RET + three NOPs, stack ending at E000h)."""
    return {
        "magic": MAGIC,
        "format_version": MK2_FORMAT_VERSION,
        "abi_version": MK2_ABI_VERSION,
        "flags": FLAGS_NONE,
        "board": BOARDS["mk2"],
        "header_size": MK2_HEADER_SIZE,
        "segment_count": 0,
        "total_segment_pages": 0,
        "image_size": 4,
        "bss_size": 4,
        "entry_offset": 0,
        "stack_size": 16,
        "segment_table_offset": MK2_HEADER_SIZE + 4,
        "primary_payload_offset": MK2_HEADER_SIZE,
        "file_size": MK2_HEADER_SIZE + 4,
        "zones": (0, 0, 0, 0),
        "stack_top": STACK_TOP,
        "reserved": 0,
    }


def base_segment_row_mk2():
    """A minimal well-formed Mk2 row: a 1-byte unbound DATA blob."""
    return {
        "id": 1,
        "kind": KIND_DATA,
        "image_size": 1,
        "bss_size": 0,
        "zone": 0,
        "flags": 0,
        "payload_offset": 0,
        "link_base": 0,
        "reserved": 0,
    }


def parse_header(data, board=None):
    """Parse the native 40-byte header, refusing a shorter file first."""
    require_board(board)
    if len(data) < MK2_HEADER_SIZE:
        raise ExeError("EXE_EXEC_ERR_FILESIZE",
                       "file is %d bytes, shorter than the %d-byte header"
                       % (len(data), MK2_HEADER_SIZE))
    fields = parse_header_prefix(data)
    fields["stack_top"] = data[36] | (data[37] << 8)
    fields["reserved"] = data[38] | (data[39] << 8)
    return fields


def parse_header_prefix(data):
    """Decode the common first 36 bytes after the complete-header size check."""
    return {
        "magic": bytes(data[0:4]),
        "format_version": data[4],
        "abi_version": data[5],
        "flags": data[6],
        "board": data[7],
        "header_size": data[8] | (data[9] << 8),
        "segment_count": data[10],
        "total_segment_pages": data[11],
        "image_size": data[12] | (data[13] << 8),
        "bss_size": data[14] | (data[15] << 8),
        "entry_offset": data[16] | (data[17] << 8),
        "stack_size": data[18] | (data[19] << 8),
        "segment_table_offset": int.from_bytes(data[20:24], "little"),
        "primary_payload_offset": int.from_bytes(data[24:28], "little"),
        "file_size": int.from_bytes(data[28:32], "little"),
        "zones": tuple(data[32:36]),
    }


def parse_segment_row(data, offset=0):
    raw = data[offset:offset + SEGMENT_ENTRY_SIZE]
    if len(raw) < SEGMENT_ENTRY_SIZE:
        raise ExeError("EXE_EXEC_ERR_SEG_TABLE",
                       "segment table is truncated")
    return {
        "id": raw[0],
        "kind": raw[1],
        "image_size": raw[2] | (raw[3] << 8),
        "bss_size": raw[4] | (raw[5] << 8),
        "zone": raw[6],
        "flags": raw[7],
        "payload_offset": int.from_bytes(raw[8:12], "little"),
        "link_base": raw[12] | (raw[13] << 8),
        "reserved": raw[14] | (raw[15] << 8),
    }


def require_board(board):
    if board not in (None, "mk2"):
        raise ExeError("EXE_EXEC_ERR_BOARD", "unknown board %r" % board)


def validate_fields(fields, file_size, board=None):
    """Return the native loader's first header violation, or None."""
    require_board(board)
    return _validate_fields_mk2(fields, file_size)


def overlap(a, a_size, b, b_size):
    """Two nonempty file extents share a byte (exec.c exe_overlap)."""
    return bool(a_size and b_size and a < b + b_size and b < a + a_size)


def _validate_fields_mk2(fields, file_size):
    """kernel/process/exec.c exe_validate_header() of the Mk2 board."""
    if fields["magic"] != MAGIC:
        return "EXE_EXEC_ERR_MAGIC"
    if fields["format_version"] != MK2_FORMAT_VERSION:
        return "EXE_EXEC_ERR_FORMAT"
    if fields["abi_version"] != MK2_ABI_VERSION:
        return "EXE_EXEC_ERR_ABI"
    if fields["flags"] != FLAGS_NONE:
        return "EXE_EXEC_ERR_FLAGS"
    if fields["board"] != BOARDS["mk2"]:
        return "EXE_EXEC_ERR_BOARD"
    if fields["header_size"] != MK2_HEADER_SIZE or fields["reserved"] != 0:
        return "EXE_EXEC_ERR_HEADER"
    if fields["image_size"] == 0:
        return "EXE_EXEC_ERR_IMAGE"
    if file_size != fields["file_size"]:
        return "EXE_EXEC_ERR_FILESIZE"
    if fields["entry_offset"] >= fields["image_size"]:
        return "EXE_EXEC_ERR_ENTRY"
    if fields["stack_size"] < MIN_STACK_SIZE:
        return "EXE_EXEC_ERR_STACK"
    if (fields["segment_count"] > MAX_SEGMENTS or
            fields["total_segment_pages"] > MAX_SEGMENT_PAGES):
        return "EXE_EXEC_ERR_SEG_SLOTS"
    table = fields["segment_table_offset"]
    table_size = fields["segment_count"] * SEGMENT_ENTRY_SIZE
    if table + table_size > U32_MAX or table + table_size > file_size:
        return "EXE_EXEC_ERR_SEG_TABLE"
    primary = fields["primary_payload_offset"]
    payload_end = primary + fields["image_size"]
    if (payload_end > U32_MAX or payload_end > file_size or
            primary < MK2_HEADER_SIZE):
        return "EXE_EXEC_ERR_FILESIZE"
    if (overlap(table, table_size, 0, MK2_HEADER_SIZE) or
            overlap(table, table_size, primary, fields["image_size"])):
        return "EXE_EXEC_ERR_SEG_TABLE"
    top, size = fields["stack_top"], fields["stack_size"]
    if top > STACK_TOP:
        return "EXE_EXEC_ERR_STACK"
    if size > top or top - size < LOAD_BASE:
        return "EXE_EXEC_ERR_COLLISION"
    stack_base = top - size
    if LOAD_BASE + fields["image_size"] > stack_base:
        return "EXE_EXEC_ERR_IMAGE_END"
    if LOAD_BASE + fields["image_size"] + fields["bss_size"] > stack_base:
        return "EXE_EXEC_ERR_BSS_END"
    pages = zone_pages(fields["zones"])
    if pages is None:
        return "EXE_EXEC_ERR_ZONE"
    for page in range(stack_base >> 13, ((top - 1) >> 13) + 1):
        if pages & (1 << page):
            return "EXE_EXEC_ERR_ZONE"
    if pages & (1 << ((LOAD_BASE + fields["entry_offset"]) >> 13)):
        return "EXE_EXEC_ERR_ENTRY"
    return None


def validate_segments_mk2(fields, rows):
    """kernel/process/exec.c exe_validate_segments(): every Mk2 row
    (parse_segment_row(...)) of a valid header, in order;
    the EXE_EXEC_ERR_* name of the first violation and the row's index,
    or (None, None)."""
    total = 0
    for index, row in enumerate(rows):
        size = row["image_size"] + row["bss_size"]
        start = row["payload_offset"]
        end = start + row["image_size"]
        if row["id"] != index + 1:
            return "EXE_EXEC_ERR_SEGMENT", index
        if row["kind"] not in (KIND_CODE, KIND_DATA):
            return "EXE_EXEC_ERR_SEG_KIND", index
        if (row["image_size"] == 0 or row["flags"] or row["reserved"] or
                size > SEG_MAX_BYTES or end > U32_MAX or
                end > fields["file_size"]):
            return "EXE_EXEC_ERR_SEGMENT", index
        own = [(0, MK2_HEADER_SIZE),
               (fields["segment_table_offset"],
                fields["segment_count"] * SEGMENT_ENTRY_SIZE),
               (fields["primary_payload_offset"], fields["image_size"])]
        own += [(other["payload_offset"], other["image_size"])
                for other in rows[:index]]
        if any(overlap(start, row["image_size"], at, length)
               for at, length in own):
            return "EXE_EXEC_ERR_SEGMENT", index
        if row["zone"] == 0:
            if row["kind"] != KIND_DATA or row["link_base"] != 0:
                return "EXE_EXEC_ERR_SEGMENT", index
        else:
            if row["zone"] > ZONES_MAX:
                return "EXE_EXEC_ERR_ZONE", index
            byte = fields["zones"][row["zone"] - 1]
            want = ZONE_USE_CODE if row["kind"] == KIND_CODE else \
                ZONE_USE_DATA
            if byte >> 6 != want:
                return "EXE_EXEC_ERR_ZONE", index
            if (row["link_base"] != (byte & 7) * SEG_SLOT_SIZE or
                    size > ((byte >> 3) & 7) * SEG_SLOT_SIZE):
                return "EXE_EXEC_ERR_SEGMENT", index
        total += segment_slots(row["image_size"], row["bss_size"])
    if total != fields["total_segment_pages"]:
        return "EXE_EXEC_ERR_SEG_SLOTS", None
    return None, None


def zone_byte(first, pages, use=ZONE_USE_DATA):
    """One header zone byte."""
    return first | (pages << 3) | (use << 6)


def zone_text(byte):
    """A zone byte as `first+count/use`, `-` for none."""
    if byte == 0:
        return "-"
    return "%d+%d/%s" % (byte & 7, (byte >> 3) & 7,
                         {ZONE_USE_DATA: "data",
                          ZONE_USE_CODE: "code"}.get(byte >> 6, "?"))


def zone_pages(zones):
    """The logical pages 1..6 the Mk2 zone bytes cover, one bit per page,
    or None when a nonzero byte is not a DATA or CODE zone of 1..6 pages
    inside pages 1..6 or two zones share a page; mirrors
    kernel/process/exec.c exe_zone_pages()."""
    used = 0
    for byte in zones:
        if byte == 0:
            continue
        first, count, use = byte & 7, (byte >> 3) & 7, byte >> 6
        if (use not in (ZONE_USE_DATA, ZONE_USE_CODE) or first == 0 or
                count == 0 or first + count > ZONE_PAGES + 1):
            return None
        bits = ((1 << count) - 1) << first
        if used & bits:
            return None
        used |= bits
    return used


def zone_label(zone):
    """A manifest zone for a message: id, name, pages and addresses."""
    first, count = zone["first"], zone["pages"]
    pages = ("page %d" % first if count == 1 else
             "pages %d-%d" % (first, first + count - 1))
    return "zone %d '%s' (%s, %04Xh-%04Xh)" % (
        zone["id"], zone["name"], pages, first * SEG_SLOT_SIZE,
        (first + count) * SEG_SLOT_SIZE - 1)


def zone_hit(zones, start, end):
    """The first manifest zone whose pages meet [start, end), or None."""
    for zone in zones or ():
        low = zone["first"] * SEG_SLOT_SIZE
        high = (zone["first"] + zone["pages"]) * SEG_SLOT_SIZE
        if start < high and low < end:
            return zone
    return None


def parse_zones(text):
    """The build option `ZONES=name=FIRST+COUNT[/code|/data]:...` as the
    manifest's `zones` list (ids 1..N in the order given).  Each zone is a
    run of COUNT logical pages from page FIRST inside pages 1-6: page 0
    holds the vectors and the syscall window, page 7 is common.  An
    unsuffixed item is a DATA zone.  The stack is checked against the
    zones where its top is known (check_stack).  Raises ExeError naming
    the item."""
    zones = []
    items = [item for item in text.split(":") if item] if text else []
    if len(items) > ZONES_MAX:
        raise ExeError("EXE_EXEC_ERR_ZONE",
                       "ZONES=%s: %d zones, at most %d"
                       % (text, len(items), ZONES_MAX))
    for item in items:
        match = re.fullmatch(r"([a-z_][a-z0-9_]{0,7})=(\d+)\+(\d+)"
                             r"(?:/(code|data))?", item)
        if not match:
            raise ExeError("EXE_EXEC_ERR_ZONE",
                           "ZONES item %r is not name=FIRST+COUNT[/code|"
                           "/data] (a lower case C name of at most 8 "
                           "characters)" % item)
        name, first, count = (match.group(1), int(match.group(2)),
                              int(match.group(3)))
        if any(zone["name"] == name for zone in zones):
            raise ExeError("EXE_EXEC_ERR_ZONE",
                           "ZONES names zone '%s' twice" % name)
        if not 1 <= first <= ZONE_PAGES or count < 1:
            raise ExeError("EXE_EXEC_ERR_ZONE",
                           "ZONES item %r: FIRST is a page 1-6 and COUNT "
                           "at least 1" % item)
        if first + count > ZONE_PAGES + 1:
            raise ExeError("EXE_EXEC_ERR_ZONE",
                           "ZONES item %r reaches page 7 (E000h-FFFFh), "
                           "which is common: a zone lies in pages 1-6"
                           % item)
        zone = {"id": len(zones) + 1, "name": name, "first": first,
                "pages": count, "use": match.group(4) or "data"}
        other = zone_hit(zones, first * SEG_SLOT_SIZE,
                         (first + count) * SEG_SLOT_SIZE)
        if other is not None:
            raise ExeError("EXE_EXEC_ERR_ZONE",
                           "%s overlaps %s" % (zone_label(zone),
                                               zone_label(other)))
        zones.append(zone)
    return zones


def parse_segments(overlays, datasegs, zones, blobs=0):
    """The build options `OVERLAYS=name@zone:...` (CODE segments) and
    `DATASEGS=name@zone:...` (bound DATA segments; an item naming a CODE
    zone is a data-only CODE segment) as a list of
    {id, name, kind, zone, base, width, data_only}: ids in declaration
    order, the CODE segments first, then the data-only CODE segments, then
    the DATA segments, then `blobs` BLOBS rows (at most 8 rows in all).
    Raises ExeError naming the item."""
    parsed = []
    by_name = {zone["name"]: zone for zone in zones or ()}
    for option, text in (("OVERLAYS", overlays), ("DATASEGS", datasegs)):
        for item in [i for i in text.split(":") if i] if text else []:
            match = re.fullmatch(r"([a-z_][a-z0-9_]{0,7})@([a-z_][a-z0-9_]"
                                 r"{0,7})", item)
            if not match:
                raise ExeError("EXE_EXEC_ERR_SEGMENT",
                               "%s item %r is not name@zone (lower case C "
                               "names of at most 8 characters)"
                               % (option, item))
            name, zname = match.group(1), match.group(2)
            if name == "permanent" or any(s["name"] == name
                                          for s in parsed):
                raise ExeError("EXE_EXEC_ERR_SEGMENT",
                               "%s names segment '%s' twice or a reserved "
                               "name" % (option, name))
            zone = by_name.get(zname)
            if zone is None:
                raise ExeError("EXE_EXEC_ERR_ZONE",
                               "%s item %r names no zone of ZONES=%s"
                               % (option, item,
                                  ":".join(by_name) or "(none)"))
            if option == "OVERLAYS" and zone["use"] != "code":
                raise ExeError("EXE_EXEC_ERR_ZONE",
                               "%s item %r: %s is a %s zone; %s takes a "
                               "zone declared /code"
                               % (option, item, zone_label(zone),
                                  zone["use"].upper(), option))
            data_only = option == "DATASEGS" and zone["use"] == "code"
            parsed.append({"name": name,
                           "kind": "DATA" if option == "DATASEGS" and
                           not data_only else "CODE",
                           "zone": zone["id"],
                           "base": zone["first"] * SEG_SLOT_SIZE,
                           "width": zone["pages"] * SEG_SLOT_SIZE,
                           "data_only": data_only})
    out = [s for s in parsed if s["kind"] == "CODE" and not s["data_only"]]
    out += [s for s in parsed if s["data_only"]]
    out += [s for s in parsed if s["kind"] == "DATA"]
    for index, segment in enumerate(out):
        segment["id"] = index + 1
    if len(out) + blobs > MAX_SEGMENTS:
        raise ExeError("EXE_EXEC_ERR_SEG_SLOTS",
                       "%d segments and %d BLOBS rows exceed the %d-row "
                       "table" % (len(out), blobs, MAX_SEGMENTS))
    return out


def check_stack(zones, stack_top, stack_size):
    """The flexible stack (STACK_TOP=, STACK=): the interval
    [stack_top - stack_size, stack_top) lies in permanent RAM, above
    0100h, at or below E000h and on no zone page.  Raises ExeError."""
    if not LOAD_BASE < stack_top <= STACK_TOP:
        raise ExeError("EXE_EXEC_ERR_STACK",
                       "stack top %04Xh is not in 0101h-E000h" % stack_top)
    if stack_size < MIN_STACK_SIZE or stack_top - stack_size < LOAD_BASE:
        raise ExeError("EXE_EXEC_ERR_COLLISION",
                       "a %d-byte stack below %04Xh does not fit above "
                       "0100h" % (stack_size, stack_top))
    zone = zone_hit(zones, stack_top - stack_size, stack_top)
    if zone is not None:
        raise ExeError("EXE_EXEC_ERR_ZONE",
                       "%s holds stack bytes (%d-byte stack, %04Xh-%04Xh)"
                       % (zone_label(zone), stack_size,
                          stack_top - stack_size, stack_top - 1))


def zones_header(zones, segments=()):
    """The text of a program's generated zones.h."""
    lines = ["/* The program's zones and segments, from its ZONES=, "
             "OVERLAYS= and",
             " * DATASEGS= options (docs/sdk.md section 7.1): ZONE_<NAME> "
             "is the",
             " * zone's id, ZONE_<NAME>_BASE its address, ZONE_<NAME>_SIZE "
             "its bytes,",
             " * ZONE_<NAME>_USE its use; SEG_<NAME> is a segment's id. */",
             "", "#ifndef KOS_ZONES_H", "#define KOS_ZONES_H", "",
             "#define %-24s %du" % ("ZONE_USE_DATA", ZONE_USE_DATA),
             "#define %-24s %du" % ("ZONE_USE_CODE", ZONE_USE_CODE), ""]
    for zone in zones:
        name = "ZONE_" + zone["name"].upper()
        lines += ["#define %-24s %du" % (name, zone["id"]),
                  "#define %-24s 0x%04Xu" % (name + "_BASE",
                                             zone["first"] * SEG_SLOT_SIZE),
                  "#define %-24s 0x%04Xu" % (name + "_SIZE",
                                             zone["pages"] * SEG_SLOT_SIZE),
                  "#define %-24s ZONE_USE_%s" % (name + "_USE",
                                                 zone["use"].upper())]
    if segments:
        lines.append("")
    for segment in segments:
        lines.append("#define %-24s %du" % ("SEG_" + segment["name"].upper(),
                                            segment["id"]))
    lines += ["", "#endif", ""]
    return "\n".join(lines)


def write_if_changed(path, content):
    """Write `content` to `path` unless the file already holds it, so
    that nothing depending on an unchanged generated file rebuilds."""
    out = Path(path)
    if out.is_file() and out.read_text() == content:
        return False
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(content)
    return True


def write_zones_header(text, path, overlays="", datasegs=""):
    """Write zones.h for the ZONES= option `text` (and the OVERLAYS= and
    DATASEGS= declarations), leaving an unchanged file untouched so that
    nothing depending on it rebuilds."""
    zones = parse_zones(text)
    write_if_changed(path, zones_header(
        zones, parse_segments(overlays, datasegs, zones)))


def check_zone_link(zones, symbols, mem, segment_areas, segment_ranges,
                    scratch, stack_size, stack_top=STACK_TOP):
    """The link rule for data zones (sdk.md): no byte of a primary area
    with a size (code, constants, data, BSS, a placed program's home
    zone), no linked byte outside the segments, no syscall scratch and no
    stack byte lies in a zone page.  Raises ExeError naming the zone and
    what lies in it."""
    if not zones:
        return
    for key in sorted(symbols):
        if not key.startswith("l__") or not symbols[key]:
            continue
        area = key[2:]
        if area in segment_areas or ("s_" + area) not in symbols:
            continue
        start = symbols["s_" + area]
        zone = zone_hit(zones, start, start + symbols[key])
        if zone is not None:
            raise ExeError("EXE_EXEC_ERR_ZONE",
                           "%s holds area %s (%04Xh-%04Xh): a zone page "
                           "carries no linked byte"
                           % (zone_label(zone), area, start,
                              start + symbols[key] - 1))
    for addr in sorted(mem):
        if any(low <= addr < low + length for low, length in segment_ranges):
            continue
        zone = zone_hit(zones, addr, addr + 1)
        if zone is not None:
            raise ExeError("EXE_EXEC_ERR_ZONE",
                           "%s holds linked content at %04Xh"
                           % (zone_label(zone), addr))
    address = symbols.get(scratch["symbol"]) if scratch else None
    if address is not None:
        zone = zone_hit(zones, address, address + scratch["size"])
        if zone is not None:
            raise ExeError("EXE_EXEC_ERR_ZONE",
                           "%s holds the syscall scratch %s at %04Xh"
                           % (zone_label(zone), scratch["symbol"], address))
    zone = zone_hit(zones, stack_top - stack_size, stack_top)
    if zone is not None:
        raise ExeError("EXE_EXEC_ERR_ZONE",
                       "%s holds stack bytes (%d-byte stack, %04Xh-%04Xh)"
                       % (zone_label(zone), stack_size,
                          stack_top - stack_size, stack_top - 1))


def initialized_symbols(symbols, limit=4):
    """The names of the writable objects EXE v2 cannot load.

    SDCC puts the initial values of writable statics in the `_INITIALIZED`
    area and a copy loop in `_INITIALIZER`: the program has no startup
    support for either, so any content there is refused.  The names come
    out of the map so the refusal points at the object to fix - a
    far-data source must hold `const` tables and zeroed objects only
   .
    """
    names = []
    start = symbols.get("s__INITIALIZED")
    length = symbols.get("l__INITIALIZED", 0)
    if start is not None and length:
        inside = sorted(name for name, address in symbols.items()
                        if start <= address < start + length)
        names = [name for name in inside if name.startswith("_")][:limit]
        if len(inside) > len(names):
            names.append("(+%d more)" % (len(inside) - len(names)))
    return names


def geometry(fields):
    top = fields.get("stack_top", STACK_TOP)
    return {
        "image_size": fields["image_size"],
        "bss_size": fields["bss_size"],
        "entry": LOAD_BASE + fields["entry_offset"],
        "stack_size": fields["stack_size"],
        "stack_base": top - fields["stack_size"],
        "stack_top": top,
    }


def validate_image(data, board=None):
    """Validate a complete .exe byte string as `board`'s loader does
    (default: the board its header names); returns (fields, geometry).
    A Mk2 image's fields carry its parsed rows as `rows`."""
    require_board(board)
    target = "mk2"
    fields = parse_header(data, target)
    code = validate_fields(fields, len(data), target)
    if code is not None:
        raise ExeError(code, "%s (file %d bytes)" % (code, len(data)))
    rows = [parse_segment_row(data, fields["segment_table_offset"] +
                              index * SEGMENT_ENTRY_SIZE)
            for index in range(fields["segment_count"])]
    code, index = validate_segments_mk2(fields, rows)
    if code is not None:
        raise ExeError(code, "%s (%s)" % (
            code, "page total" if index is None
            else "segment %d" % (index + 1)))
    fields["rows"] = rows
    return fields, geometry(fields)


def reported_name(code):
    """Human-readable boundary name for a EXE_EXEC_ERR_* key."""
    return code if code.startswith("EXE_") else str(code)


# --- manifest handling -----------------------------------------------------

def _non_negative_int(value):
    return isinstance(value, int) and not isinstance(value, bool) and value >= 0


def load_manifest(path, board="mk2"):
    require_board(board)
    try:
        manifest = json.loads(Path(path).read_text())
    except OSError as exc:
        raise ExeError("EXE_EXEC_ERR_ARG", "cannot read manifest: %s" % exc)
    except ValueError as exc:
        raise ExeError("EXE_EXEC_ERR_ARG",
                       "manifest is not valid JSON: %s" % exc)
    if not isinstance(manifest, dict):
        raise ExeError("EXE_EXEC_ERR_ARG", "manifest must be an object")
    unknown = set(manifest) - MANIFEST_KEYS
    if unknown:
        raise ExeError("EXE_EXEC_ERR_ARG",
                       "unknown manifest keys: %s" % ", ".join(sorted(unknown)))
    if manifest.get("format") != "exe-v2":
        raise ExeError("EXE_EXEC_ERR_ARG",
                       "manifest format must be 'exe-v2'")
    for key in ("name", "input", "map", "entry", "entry_offset",
                "image_size", "bss_size", "stack_size"):
        if key not in manifest:
            raise ExeError("EXE_EXEC_ERR_ARG",
                           "manifest is missing '%s'" % key)
    for key in ("entry_offset", "image_size", "bss_size", "stack_size"):
        if not _non_negative_int(manifest[key]):
            raise ExeError("EXE_EXEC_ERR_ARG",
                           "manifest '%s' must be a non-negative integer" % key)
    scratch = manifest.get("scratch")
    if scratch is not None:
        if (not isinstance(scratch, dict) or "symbol" not in scratch
                or "size" not in scratch
                or not isinstance(scratch["size"], int)
                or scratch["size"] <= 0):
            raise ExeError("EXE_EXEC_ERR_ARG",
                           "manifest 'scratch' must be {symbol, size>0}")
    _validate_mk2_segment_manifest(manifest.get("segments"))
    top = manifest.get("stack_top", STACK_TOP)
    if not _non_negative_int(top):
        raise ExeError("EXE_EXEC_ERR_ARG",
                       "manifest 'stack_top' must be a non-negative "
                       "integer")
    _validate_zone_manifest(manifest.get("zones"))
    return manifest


def _validate_mk2_segment_manifest(segments):
    """A Mk2 manifest's rows: ids 1..N in order (at most 8); kind CODE
    with `zone` and the linked `area`/`bss_area` pair, or DATA with either
    that pair and a `zone` (a bound DATA segment) or a payload `input` and
    `bss_size` (a blob, no zone)."""
    if segments is None:
        return
    if not isinstance(segments, list):
        raise ExeError("EXE_EXEC_ERR_ARG",
                       "manifest 'segments' must be a list")
    if len(segments) > MAX_SEGMENTS:
        raise ExeError("EXE_EXEC_ERR_SEG_SLOTS",
                       "%d segments exceed the %d-row table"
                       % (len(segments), MAX_SEGMENTS))
    for index, segment in enumerate(segments):
        label = "segment %d" % (index + 1)
        if not isinstance(segment, dict):
            raise ExeError("EXE_EXEC_ERR_ARG", "%s must be an object" % label)
        unknown = set(segment) - MK2_SEGMENT_MANIFEST_KEYS
        if unknown:
            raise ExeError("EXE_EXEC_ERR_ARG",
                           "unknown %s keys: %s"
                           % (label, ", ".join(sorted(unknown))))
        if segment.get("id") != index + 1:
            raise ExeError("EXE_EXEC_ERR_SEGMENT",
                           "%s declares id %r; ids are 1..N in list order"
                           % (label, segment.get("id")))
        kind = segment.get("kind")
        if kind not in ("CODE", "DATA"):
            raise ExeError("EXE_EXEC_ERR_SEG_KIND",
                           "%s kind %r: a Zephyr-80 Mk2 row is CODE or DATA"
                           "%s" % (label, kind,
                                   "; FAR_CODE is the Zephyr-80 far layout "
                                   "(declare OVERLAYS=)"
                                   if kind == "FAR_CODE" else ""))
        if "area" in segment or kind == "CODE":
            for key in ("area", "bss_area"):
                if not isinstance(segment.get(key), str) or not segment[key]:
                    raise ExeError("EXE_EXEC_ERR_ARG",
                                   "%s kind %s needs its linked '%s'"
                                   % (label, kind, key))
            if not _non_negative_int(segment.get("zone")) or \
                    not 1 <= segment["zone"] <= ZONES_MAX:
                raise ExeError("EXE_EXEC_ERR_ZONE",
                               "%s needs the 'zone' id 1-4 it is linked "
                               "in" % label)
            if "input" in segment or "bss_size" in segment:
                raise ExeError("EXE_EXEC_ERR_ARG",
                               "%s: a linked row takes 'area'/'bss_area'; "
                               "the map supplies its sizes" % label)
        else:
            if not isinstance(segment.get("input"), str) or \
                    not segment["input"]:
                raise ExeError("EXE_EXEC_ERR_ARG",
                               "%s kind DATA needs 'input' (a payload "
                               "file) or a linked 'area'" % label)
            if not _non_negative_int(segment.get("bss_size")):
                raise ExeError("EXE_EXEC_ERR_ARG",
                               "%s needs a non-negative 'bss_size'" % label)
            if segment.get("zone", 0) != 0 or "bss_area" in segment:
                raise ExeError("EXE_EXEC_ERR_SEGMENT",
                               "%s: a blob is bound to no zone" % label)


def _validate_zone_manifest(zones):
    """The manifest's zone declarations: their shape and encodability.  The
    page rules (Z1-Z4) are the header's, checked when it is built."""
    if zones is None:
        return
    if not isinstance(zones, list):
        raise ExeError("EXE_EXEC_ERR_ARG", "manifest 'zones' must be a list")
    if len(zones) > ZONES_MAX:
        raise ExeError("EXE_EXEC_ERR_ZONE",
                       "%d zones exceed the %d zone ids"
                       % (len(zones), ZONES_MAX))
    for index, zone in enumerate(zones):
        label = "zone %d" % (index + 1)
        if not isinstance(zone, dict):
            raise ExeError("EXE_EXEC_ERR_ARG", "%s must be an object" % label)
        unknown = set(zone) - ZONE_MANIFEST_KEYS
        if unknown:
            raise ExeError("EXE_EXEC_ERR_ARG", "unknown %s keys: %s"
                           % (label, ", ".join(sorted(unknown))))
        for key in ("id", "name", "first", "pages", "use"):
            if key not in zone:
                raise ExeError("EXE_EXEC_ERR_ARG",
                               "%s is missing '%s'" % (label, key))
        if zone["id"] != index + 1:
            raise ExeError("EXE_EXEC_ERR_ARG",
                           "%s declares id %r; ids are 1..N in list order"
                           % (label, zone["id"]))
        if (not isinstance(zone["name"], str) or
                not re.fullmatch(r"[a-z_][a-z0-9_]{0,7}", zone["name"])):
            raise ExeError("EXE_EXEC_ERR_ARG",
                           "%s name must be a lower-case C identifier of "
                           "at most 8 characters" % label)
        if zone["use"] not in ZONE_USES:
            raise ExeError("EXE_EXEC_ERR_ZONE",
                           "%s use %r is not one of %s"
                           % (label, zone["use"], ", ".join(ZONE_USES)))
        for key in ("first", "pages"):
            if not _non_negative_int(zone[key]) or zone[key] > 7:
                raise ExeError("EXE_EXEC_ERR_ZONE",
                               "%s %s %r is not a page number 1..6"
                               % (label, key, zone[key]))


def zone_bytes(zones):
    """The header's four zone bytes for a manifest's declarations."""
    out = [0] * ZONES_MAX
    for zone in zones or ():
        out[zone["id"] - 1] = zone_byte(zone["first"], zone["pages"],
                                        ZONE_USES[zone["use"]])
    return tuple(out)


def _resolve(raw, manifest_path, objdir):
    candidate = Path(raw)
    if candidate.is_absolute():
        return candidate
    base = Path(objdir) if objdir else Path(manifest_path).resolve().parent
    return base / candidate


# --- packing ----------------------------------------------------------------


# --- the Zephyr-80 Mk2 container ---------------------------------------------

def area_streams(mem, symbols, objects=None):
    """The linked bytes of each area: {area: {address: byte}}.

    Several areas share an address when segments share a zone, and the
    linker writes one byte per area there, module by module in link
    order.  With `objects` (the placed objects in link order) each written
    byte is given to the area of the module that wrote it: the module's
    offset in its area is the size of that area in the objects before it,
    its T lines say which bytes it writes, and the n-th byte the link
    wrote at an address is the n-th writer's.  Without them, an address
    must lie in exactly one linked area.  Raises ExeError naming the
    address when the link and the owners disagree."""
    streams = {}
    if objects:
        import exeplace
        writers = {}
        offset = {}
        for path in objects:
            with open(path, "rb") as handle:
                text = handle.read().decode("latin-1")
            module = exeplace.Module(path, path, text)
            for index, (name, size, flags) in enumerate(module.areas):
                start = offset.get(name, 0)
                offset[name] = start + size
                written = module.images.get(index)
                if not written:
                    continue
                base = symbols.get("s_" + name)
                if base is None:
                    raise ExeError("EXE_EXEC_ERR_ARG",
                                   "%s: area %s has no s_%s in the map"
                                   % (path, name, name))
                for at in written:
                    writers.setdefault(base + start + at, []).append(name)
        for addr in sorted(set(mem) | set(writers)):
            values = mem.get(addr, [])
            owners = writers.get(addr, [])
            if len(owners) != len(values):
                raise ExeError(
                    "EXE_EXEC_ERR_ARG",
                    "the link wrote %d byte(s) at %04Xh, the placed "
                    "objects own %d (%s): the streams of overlapping areas "
                    "are separated by their modules"
                    % (len(values), addr, len(owners),
                       ", ".join(owners) or "none"))
            for name, byte in zip(owners, values):
                streams.setdefault(name, {})[addr] = byte
        return streams
    extents = [(key[2:], symbols["s_" + key[2:]], length)
               for key, length in symbols.items()
               if key.startswith("l__") and length and
               ("s_" + key[2:]) in symbols]
    for addr, values in sorted(mem.items()):
        covering = [name for name, start, length in extents
                    if start <= addr < start + length]
        if len(values) != 1 or len(covering) > 1:
            raise ExeError(
                "EXE_EXEC_ERR_ARG",
                "linked content at %04Xh: %d byte(s) under area(s) %s; "
                "overlapping areas need the placed objects to name their "
                "owners" % (addr, len(values), ", ".join(covering) or
                            "none"))
        streams.setdefault(covering[0] if covering else None,
                           {})[addr] = values[0]
    return streams


def _check_primary(manifest, symbols, image_size):
    """The entry, BSS and initialized-data rules of the primary image
    (the scratch is _check_scratch's, after the zone rule)."""
    entry_name = manifest["entry"]
    entry_offset = manifest["entry_offset"]
    image_end = LOAD_BASE + image_size
    if entry_offset >= image_size:
        raise ExeError("EXE_EXEC_ERR_ENTRY",
                       "declared entry_offset %d is outside the image"
                       % entry_offset)
    if entry_name not in symbols:
        raise ExeError("EXE_EXEC_ERR_ARG",
                       "map has no entry symbol %s" % entry_name)
    if symbols[entry_name] != LOAD_BASE + entry_offset:
        raise ExeError("EXE_EXEC_ERR_ARG",
                       "entry %s is at %04Xh, declared offset says %04Xh"
                       % (entry_name, symbols[entry_name],
                          LOAD_BASE + entry_offset))
    if symbols.get("s__DATA") != image_end:
        raise ExeError("EXE_EXEC_ERR_ARG",
                       "BSS base s__DATA is %04Xh, expected image end %04Xh"
                       % (symbols.get("s__DATA", -1), image_end))
    if symbols.get("l__DATA", 0) > manifest["bss_size"]:
        raise ExeError("EXE_EXEC_ERR_ARG",
                       "BSS is %d bytes, declared bss_size is %d"
                       % (symbols.get("l__DATA", 0), manifest["bss_size"]))
    if (symbols.get("l__INITIALIZED", 0) != 0
            or symbols.get("l__INITIALIZER", 0) != 0):
        names = initialized_symbols(symbols)
        raise ExeError(
            "EXE_EXEC_ERR_ARG",
            "initialized writable data is not supported by EXE v2%s; a "
            "program holds `const` tables and zeroed objects only, and "
            "initializes writable data at run time"
            % (": %s" % ", ".join(names) if names else
               " (_INITIALIZED/_INITIALIZER are non-empty)"))


def _check_scratch(scratch, symbols):
    """The syscall scratch lies in the argument window 0100h-1FFFh."""
    if scratch is None:
        return
    address = symbols.get(scratch["symbol"])
    if address is None:
        raise ExeError("EXE_EXEC_ERR_ARG",
                       "map has no scratch symbol %s" % scratch["symbol"])
    if not (LOAD_BASE <= address
            and address + scratch["size"] <= SYSCALL_WINDOW_END):
        raise ExeError("EXE_EXEC_ERR_ARG",
                       "scratch %s at %04Xh (size %d) is not inside the "
                       "syscall argument window 0100h-1FFFh"
                       % (scratch["symbol"], address, scratch["size"]))


def _check_runs(runs, symbols, segment_areas):
    """A placed program's link accounting: every primary area with bytes
    lies inside one permanent run, and no two of them share a byte."""
    spans = []
    for key in sorted(symbols):
        if not key.startswith("l__") or not symbols[key]:
            continue
        area = key[2:]
        if area in segment_areas or ("s_" + area) not in symbols:
            continue
        start = symbols["s_" + area]
        end = start + symbols[key]
        if not any(run["start"] <= start and end <= run["end"]
                   for run in runs):
            raise ExeError("EXE_EXEC_ERR_ARG",
                           "area %s (%04Xh-%04Xh) leaves the permanent runs "
                           "%s: the placement's fixed sizes do not match "
                           "the link" % (area, start, end - 1, ", ".join(
                               "%04Xh-%04Xh" % (r["start"], r["end"] - 1)
                               for r in runs)))
        spans.append((start, end, area))
    spans.sort()
    for (a0, a1, an), (b0, b1, bn) in zip(spans, spans[1:]):
        if b0 < a1:
            raise ExeError("EXE_EXEC_ERR_ARG",
                           "areas %s and %s share %04Xh-%04Xh"
                           % (an, bn, b0, min(a1, b1) - 1))


def pack(manifest_path, out_path, objdir=None, report_path=None,
         board="mk2"):
    """Pack a Zephyr-80 Mk2 program: format 4, the stack below its
    `stack_top`, CODE and bound DATA segments from their linked areas at
    their zone bases, blobs from payload files."""
    require_board(board)
    manifest = load_manifest(manifest_path, "mk2")
    ihx_path = _resolve(manifest["input"], manifest_path, objdir)
    map_path = _resolve(manifest["map"], manifest_path, objdir)
    if not ihx_path.is_file():
        raise ExeError("EXE_EXEC_ERR_ARG", "input not found: %s" % ihx_path)
    if not map_path.is_file():
        raise ExeError("EXE_EXEC_ERR_ARG", "map not found: %s" % map_path)
    try:
        mem = ihx.parse_ihx(ihx_path.read_text(), multi=True)
    except ihx.LayoutError as exc:
        raise ExeError("EXE_EXEC_ERR_ARG", "IHX rejected: %s" % exc)
    symbols = ihx.parse_map_symbols(map_path.read_text())
    zones = manifest.get("zones") or []
    for zone in zones:
        if zone_pages(zone_bytes([dict(zone, id=1)])) is None:
            raise ExeError("EXE_EXEC_ERR_ZONE",
                           "%s is not a zone of pages 1-6" % zone_label(zone))
    if zone_pages(zone_bytes(zones)) is None:
        raise ExeError("EXE_EXEC_ERR_ZONE", "the zones share a page")
    image_size = manifest["image_size"]
    bss_size = manifest["bss_size"]
    stack_size = manifest["stack_size"]
    stack_top = manifest.get("stack_top", STACK_TOP)
    check_stack(zones, stack_top, stack_size)
    placement = manifest.get("placement") or {}
    objects = [str(_resolve(path, manifest_path, objdir))
               for path in placement.get("objects", ())]
    streams = area_streams(mem, symbols, objects)
    declared = manifest.get("segments") or []
    by_id = {zone["id"]: zone for zone in zones}
    segment_areas = set()
    for row in declared:
        segment_areas.update(row[k] for k in ("area", "bss_area") if k in row)

    # The segments: a linked row's area starts at its zone base, its BSS
    # area right after it, both inside the zone.
    rows, payloads = [], []
    for index, row in enumerate(declared):
        label = "segment %d%s" % (index + 1, " '%s'" % row["name"]
                                  if row.get("name") else "")
        if "area" in row:
            zone = by_id.get(row["zone"])
            if zone is None:
                raise ExeError("EXE_EXEC_ERR_ZONE",
                               "%s names zone %d, which is not declared"
                               % (label, row["zone"]))
            want = "code" if row["kind"] == "CODE" else "data"
            if zone["use"] != want:
                raise ExeError("EXE_EXEC_ERR_ZONE",
                               "%s is %s but %s is a %s zone"
                               % (label, row["kind"], zone_label(zone),
                                  zone["use"].upper()))
            base = zone["first"] * SEG_SLOT_SIZE
            width = zone["pages"] * SEG_SLOT_SIZE
            area, bss_area = row["area"], row["bss_area"]
            start = symbols.get("s_" + area)
            length = symbols.get("l_" + area)
            if start is None or length is None:
                raise ExeError("EXE_EXEC_ERR_ARG",
                               "%s: map has no s_%s/l_%s area"
                               % (label, area, area))
            if start != base:
                raise ExeError("EXE_EXEC_ERR_SEGMENT",
                               "%s: area %s is linked at %04Xh, not at its "
                               "zone base %04Xh (%s)"
                               % (label, area, start, base, zone_label(zone)))
            bss_start = symbols.get("s_" + bss_area)
            bss_length = symbols.get("l_" + bss_area, 0)
            if bss_length and bss_start != start + length:
                raise ExeError("EXE_EXEC_ERR_SEGMENT",
                               "%s: BSS area %s starts at %04Xh, not at the "
                               "image end %04Xh"
                               % (label, bss_area, bss_start or 0,
                                  start + length))
            if length + bss_length > width:
                raise ExeError("EXE_EXEC_ERR_SEGMENT",
                               "%s: %s + %s is %d bytes, over the %d-byte "
                               "%s" % (label, area, bss_area,
                                       length + bss_length, width,
                                       zone_label(zone)))
            if length == 0:
                raise ExeError("EXE_EXEC_ERR_SEGMENT",
                               "%s: area %s carries no byte; a segment "
                               "needs an image" % (label, area))
            stream = streams.get(area, {})
            stray = [a for a in stream if not start <= a < start + length]
            if stray:
                raise ExeError("EXE_EXEC_ERR_SEGMENT",
                               "%s: bytes at %04Xh outside its area %s"
                               % (label, stray[0], area))
            payload = bytes(stream.get(a, 0)
                            for a in range(start, start + length))
            rows.append({"id": row["id"],
                         "kind": KIND_CODE if row["kind"] == "CODE"
                         else KIND_DATA,
                         "image_size": length, "bss_size": bss_length,
                         "zone": row["zone"], "flags": 0,
                         "payload_offset": 0, "link_base": base,
                         "reserved": 0})
        else:
            payload_path = _resolve(row["input"], manifest_path, objdir)
            if not payload_path.is_file():
                raise ExeError("EXE_EXEC_ERR_ARG",
                               "%s payload not found: %s"
                               % (label, payload_path))
            payload = payload_path.read_bytes()
            if not payload or len(payload) + row["bss_size"] > SEG_MAX_BYTES:
                raise ExeError("EXE_EXEC_ERR_SEGMENT",
                               "%s: a blob holds 1-%d bytes with its BSS"
                               % (label, SEG_MAX_BYTES))
            rows.append({"id": row["id"], "kind": KIND_DATA,
                         "image_size": len(payload),
                         "bss_size": row["bss_size"], "zone": 0, "flags": 0,
                         "payload_offset": 0, "link_base": 0, "reserved": 0})
        payloads.append(payload)

    # The primary image: every other linked byte, inside 0100h..image end
    # and on no zone page.
    image_end = LOAD_BASE + image_size
    primary = {}
    for area, stream in streams.items():
        if area in segment_areas:
            continue
        primary.update(stream)
    outside = [a for a in sorted(primary)
               if a < LOAD_BASE or a >= image_end]
    if outside:
        raise ExeError("EXE_EXEC_ERR_ARG",
                       "linked content at %04Xh lies outside the declared "
                       "image %04Xh-%04Xh and the declared segments"
                       % (outside[0], LOAD_BASE, image_end - 1))
    _check_primary(manifest, symbols, image_size)
    check_zone_link(zones, symbols, {a: [b] for a, b in primary.items()},
                    segment_areas, [], manifest.get("scratch"), stack_size,
                    stack_top)
    _check_scratch(manifest.get("scratch"), symbols)
    if placement.get("runs"):
        _check_runs(placement["runs"], symbols, segment_areas)
    if placement.get("objects"):
        import exeplace
        problems = exeplace.verify(
            objects, board="mk2",
            data_only=placement.get("data_only", ()))
        if problems:
            raise ExeError("EXE_EXEC_ERR_ARG",
                           "the link rule: %s" % "; ".join(problems[:4]))
    image = bytearray((IMAGE_FILL,) * image_size)
    for addr, byte in primary.items():
        image[addr - LOAD_BASE] = byte
    image = bytes(image)

    table = MK2_HEADER_SIZE + image_size
    cursor = table + len(rows) * SEGMENT_ENTRY_SIZE
    for row in rows:
        cursor = align(cursor, PAYLOAD_ALIGN)
        row["payload_offset"] = cursor
        cursor += row["image_size"]
    fields = base_fields_mk2()
    fields.update({
        "segment_count": len(rows),
        "total_segment_pages": sum(segment_slots(r["image_size"],
                                                 r["bss_size"])
                                   for r in rows),
        "image_size": image_size, "bss_size": bss_size,
        "entry_offset": manifest["entry_offset"], "stack_size": stack_size,
        "segment_table_offset": table, "file_size": cursor,
        "zones": zone_bytes(zones), "stack_top": stack_top,
    })
    output = bytearray(build_header(fields))
    output += image
    for row in rows:
        output += build_segment_row(row)
    for row, payload in zip(rows, payloads):
        output += bytes(row["payload_offset"] - len(output))
        output += payload
    assert len(output) == cursor
    validate_image(bytes(output), "mk2")

    out = Path(out_path)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(output)
    result = {
        "tool": "exepack.py", "format": "exe-v2", "board": "mk2",
        "name": manifest["name"], "output": str(out), "size": len(output),
        "sha256": hashlib.sha256(output).hexdigest(),
        "header": {key: (value.hex() if key == "magic" else value)
                   for key, value in sorted(fields.items())},
        "image": {"size": image_size,
                  "sha256": hashlib.sha256(image).hexdigest(),
                  "linked_bytes": len(primary),
                  "fill_bytes": image.count(IMAGE_FILL)},
        "bss": {"size": bss_size, "linked": symbols.get("l__DATA", 0)},
        "stack": {"size": stack_size, "base": stack_top - stack_size,
                  "top": stack_top},
        "entry": {"symbol": manifest["entry"],
                  "address": symbols[manifest["entry"]],
                  "offset": manifest["entry_offset"]},
        "scratch": manifest.get("scratch"),
        "zones": zones,
        "segments": [
            {"id": row["id"], "name": declared[i].get("name"),
             "kind": "CODE" if row["kind"] == KIND_CODE else "DATA",
             "zone": row["zone"], "link_base": row["link_base"],
             "image_size": row["image_size"], "bss_size": row["bss_size"],
             "payload_offset": row["payload_offset"],
             "sha256": hashlib.sha256(payloads[i]).hexdigest()}
            for i, row in enumerate(rows)],
    }
    if report_path is not None:
        report = Path(report_path)
        report.parent.mkdir(parents=True, exist_ok=True)
        report.write_text(json.dumps(result, indent=2, sort_keys=True) + "\n")
    return result


def dump(path, board=None):
    data = Path(path).read_bytes()
    fields, geo = validate_image(data, board)
    image = data[fields["primary_payload_offset"]:
                 fields["primary_payload_offset"] + fields["image_size"]]
    lines = [
        "exepack: %s (%d bytes)" % (path, len(data)),
        "  magic %s  format %d  abi %d  flags %d"
        % (fields["magic"].decode("ascii", "replace"),
           fields["format_version"], fields["abi_version"],
           fields["flags"]),
        "  header_size %d  segments %d/%d %s  image_size %d  bss_size %d"
        % (fields["header_size"], fields["segment_count"],
           fields["total_segment_pages"],
           "pages", fields["image_size"],
           fields["bss_size"]),
        "  entry_offset %d  stack_size %d  board %s  zones %s"
        % (fields["entry_offset"], fields["stack_size"],
           BOARD_NAMES[fields["board"]],
           " ".join(zone_text(byte) for byte in fields["zones"])),
        "  table %08Xh  primary payload %08Xh  file_size %d"
        % (fields["segment_table_offset"],
           fields["primary_payload_offset"], fields["file_size"]),
        "  entry %04Xh  image %04Xh-%04Xh  bss %04Xh-%04Xh  stack %04Xh-%04Xh"
        % (geo["entry"], LOAD_BASE, LOAD_BASE + fields["image_size"] - 1,
           LOAD_BASE + fields["image_size"],
           LOAD_BASE + fields["image_size"] + fields["bss_size"] - 1,
           geo["stack_base"], geo["stack_top"] - 1),
        "  image sha256 %s" % hashlib.sha256(image).hexdigest(),
        "  file  sha256 %s" % hashlib.sha256(data).hexdigest(),
    ]
    for row in fields.get("rows", ()):
        lines.append(
            "  segment %d  kind %s  zone %d  base %04Xh  image %d  bss %d"
            "  payload %08Xh"
            % (row["id"], "CODE" if row["kind"] == KIND_CODE else "DATA",
               row["zone"], row["link_base"], row["image_size"],
               row["bss_size"], row["payload_offset"]))
    return "\n".join(lines)


def get_field(manifest_path, field, board="mk2"):
    manifest = load_manifest(manifest_path, board)
    if field not in ("image_size", "bss_size", "stack_size"):
        raise ExeError("EXE_EXEC_ERR_ARG",
                       "get supports image_size, bss_size, stack_size")
    return int(manifest[field])


def main(argv):
    parser = argparse.ArgumentParser(
        prog="exepack.py", description="KonaOS EXE v2 packer/validator")
    sub = parser.add_subparsers(dest="mode", required=True)

    pack_cmd = sub.add_parser("pack", help="build a .exe from linked objects")
    pack_cmd.add_argument("manifest")
    pack_cmd.add_argument("output")
    pack_cmd.add_argument("--objdir", default=None,
                          help="base directory for manifest input paths")
    pack_cmd.add_argument("--report", default=None,
                          help="write a deterministic JSON report")
    pack_cmd.add_argument("--board", default="mk2", choices=sorted(BOARDS),
                          help="the CPU board the program is built for")

    for name in ("validate", "dump"):
        cmd = sub.add_parser(name, help="%s a .exe" % name)
        cmd.add_argument("image")
        cmd.add_argument("--board", default=None, choices=sorted(BOARDS),
                         help="validate with the native Mk2 loader contract")

    get_cmd = sub.add_parser("get", help="read one manifest layout field")
    get_cmd.add_argument("manifest")
    get_cmd.add_argument("field")
    get_cmd.add_argument("--board", default="mk2", choices=sorted(BOARDS),
                         help="the manifest board (default: mk2)")

    zones_cmd = sub.add_parser("zones",
                               help="write zones.h for a ZONES= option")
    zones_cmd.add_argument("zones")
    zones_cmd.add_argument("header")
    zones_cmd.add_argument("--overlays", default="",
                           help="the OVERLAYS= option (Mk2 CODE segments)")
    zones_cmd.add_argument("--datasegs", default="",
                           help="the DATASEGS= option (bound DATA segments)")

    args = parser.parse_args(argv)
    try:
        if args.mode == "pack":
            result = pack(args.manifest, args.output, objdir=args.objdir,
                          report_path=args.report, board=args.board)
            entry_address = result["entry"]["address"]
            print("exepack: %s -> %s (%d bytes, entry %04Xh, sha256 %s)"
                  % (args.manifest, args.output, result["size"],
                     entry_address,
                     result["sha256"][:16]))
        elif args.mode == "validate":
            data = Path(args.image).read_bytes()
            validate_image(data, args.board)
            print("exepack: %s OK (%d bytes, sha256 %s)"
                  % (args.image, len(data),
                     hashlib.sha256(data).hexdigest()))
        elif args.mode == "dump":
            print(dump(args.image, args.board))
        elif args.mode == "zones":
            write_zones_header(args.zones, args.header, args.overlays,
                               args.datasegs)
        else:
            print(get_field(args.manifest, args.field, args.board))
    except ExeError as exc:
        print("exepack: %s: %s" % (reported_name(exc.code), exc),
              file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
