#!/usr/bin/env python3
"""Pack the placed kernel, driver backing and recovery store into physical ROM.

Each linked byte belongs to a checked contribution with explicit ROM backing.
The image is 512 KiB. Unwritten bytes remain FFh.
"""

import binascii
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
# The image header (memory.inc, docs/boot.md): 32 bytes at 00E0h of the
# first page. The checksum of the first 256 bytes comes out as zero, that of
# the rest is a field.
HEADER = 0x00E0
HEADER_END = 0x0100
HEADER_MAGIC = b"KonaOS"
HEADER_FORMAT = 1
HEADER_LABEL_SIZE = 16
MAX_IMAGE_PAGES = 60
IOC_LEVEL = 76  # CMD_RT_CLOCK; 77 only makes the mouse cheaper, drivers/hid/hid.c polls below it
KONAOS_VERSION = tuple(map(int, re.search(  # three bytes, from abi/kos/version.h
    r'KOS_VERSION "(\d+)\.(\d+)\.(\d+)"',
    (Path(__file__).resolve().parents[1] / "abi/kos/version.h").read_text(encoding="ascii")).groups()))

DRIVER_GENERATION_SIZE = 32  # Private KDRV trailer in formats/include/mod.h

COMMON_BASE = 0xE000
COMMON_CODE_END = 0xFD00
# Architectural ceiling on the packed `_COMMON` + `_COMMON_DATA` run
# (architecture 9).  The generated memory include overrides
# it; this literal only seeds the synthetic host path.
COMMON_CEILING = 0x0C00
IRQ_VECTOR_BASE = 0xFD00

RST30_VECTOR = 0x0030

def verify_rst30_stub(mem, symbols):
    """Check the 0030h vector symbol and its JP-to-syscall bytes.

    Args:
        mem: Borrowed address-to-byte mapping; absent bytes read asFFh.
        symbols: Borrowed linker symbol mapping, with kos_syscall_entry target.
    Returns:
        None after the vector address and all three bytes match.
    Raises:
        LayoutError: Vector symbol, target presence or little-endian JP differs.

    Neither mapping is mutated; target bytes are masked to 16 bits."""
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
    """Check the linked IM2 page, guard and straddling unexpected-vector word.

    mem is a borrowed address-to-byte map (missing bytes useFFh); symbols is
    the borrowed linker symbol map. Return None when irq_vector_page=FD00h,
    irq_vector_guard=FE00h and the little-endian word atFDFFh equals
    irq_ff_unexpected. Raise LayoutError for any mismatch/missing symbol.
    No input is mutated."""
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
    """Return common (code,data,used,capacity) byte counts, or None if absent.

    symbols is a borrowed wide-map symbol dictionary; s__COMMON, l__COMMON
    and l__COMMON_DATA must all exist to produce a tuple. Raise LayoutError
    if code+data exceeds theE000h..FCFFh capacity or COMMON_CEILING. This
    checks sizes, not placement of the supplied base. Inputs remain unchanged."""
    base = symbols.get("s__COMMON")
    code = symbols.get("l__COMMON")
    data = symbols.get("l__COMMON_DATA")
    if base is None or code is None or data is None:
        return None
    data += symbols.get("l__COMMON_CONST", 0)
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


def common_symbol_ledger(map_text, *, object_directory=Path(".")):
    """Attribute common bytes to linked objects and symbol intervals.

    Args:
        map_text: Wide-map text including Files Linked and common area symbols.
        object_directory: Base directory used by the link for relative object paths.
    Returns:
        list[dict]: Area, logical address, byte count, object path and sorted
            symbol aliases per interval, retaining object/area traversal order.
    Raises:
        LayoutError: A symbol offset leaves its area or object sizes disagree
            with linked common totals.
        KeyError: Required common base/size map symbols are missing.
        OSError: A referenced .rel file cannot be read.
    Side effects:
        Reads the recorded .rel paths relative to the specified linker directory.
    Algorithm:
        Seed per-area positions from the map, then read linked objects in order.
        Flush each .rel area at its successor/end, partitioning sorted offsets
        into intervals; aliases share an interval and zero prefixes are retained.
        Compare final per-area positions with map totals before returning rows.
        Failure discards the local ledger; no output file is written."""
    # Phase 1: Establish map bases and link-order object ownership.
    symbols = parse_map_symbols(map_text)
    objects = re.findall(r"^(.+\.rel)\s+\[\s*\S+\s*\]\s*$",
                         map_text, re.MULTILINE)
    positions = {area: symbols["s_" + area]
                 for area in ("_COMMON", "_COMMON_DATA")}
    if "s__COMMON_CONST" in symbols:
        positions["_COMMON_CONST"] = symbols["s__COMMON_CONST"]
    rows = []
    # Phase 2: Read each object and flush its common-area intervals.
    for filename in objects:
        area, size, names = None, 0, {}

        def emit():
            """Append intervals for the enclosing object's current common area.

            Reads filename,area,size,names and mutates captured rows, positions and
            names (adding offset 0). Skips other/empty areas. Symbol aliases are sorted,
            zero-byte end labels remain rows, and positions advances by size only after
            all intervals append. LayoutError on out-of-area offsets may leave local
            rows partially populated; the enclosing routine then abandons them.
            Algorithm:
                Establish base and prefix boundary, emit sorted adjacent intervals, then
                advance the area's next-object base; no filesystem operation occurs."""
            if area not in positions or not size:
                return
            # Phase 1: Include the unlabelled prefix before sorting boundaries.
            base = positions[area]
            names.setdefault(0, [])
            starts = sorted(names)
            # Phase 2: Emit each alias group once, checking interval bounds.
            for index, offset in enumerate(starts):
                end = starts[index + 1] if index + 1 < len(starts) else size
                if offset > size or end > size:
                    raise LayoutError("%s symbol leaves %s" % (filename, area))
                rows.append(dict(area=area, address=base + offset,
                                 bytes=end - offset, object=filename,
                                 symbols=sorted(names[offset])))
            # Phase 3: Advance only after the whole area has been attributed.
            positions[area] += size

        for line in (object_directory / filename).read_text().splitlines():
            match = re.match(r"A (\S+) size ([0-9A-Fa-f]+) ", line)
            if match:
                emit()
                area, size, names = match[1], int(match[2], 16), {}
            elif area in positions:
                match = re.match(r"S (\S+) Def([0-9A-Fa-f]+)$", line)
                if match:
                    names.setdefault(int(match[2], 16), []).append(match[1])
        emit()
    # Phase 3: Refuse a ledger whose object totals differ from the link map.
    for area, end in positions.items():
        if end != symbols["s_" + area] + symbols["l_" + area]:
            raise LayoutError("common ledger object sizes disagree with %s" % area)
    return rows


def _z80_length_table():
    """Return 256 immutable primary-opcode lengths in bytes.

    Unknown/default entries are 1; immediate forms are 2 or 3. Prefix and indexed
    displacement decoding is a consumer responsibility, not included here."""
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


SYSTEM_PAGE = 0x2000


def layout(memory_inc):
    """Read numeric memory.inc assignments and return their name/value mapping.

    Args:
        memory_inc: Readable path with decimal/0x numeric assignments; text after
            semicolon is ignored. Expressions are not evaluated.
    Raises:
        LayoutError: One of the required image/store names is absent.
        OSError: Input cannot be read.
        ValueError: A recognized numeric prefix cannot be parsed with base 0.

    The expression is matched by numeric prefix, not anchored at line end.
    Later recognized assignments overwrite earlier values. Required names are
    checked, but geometry relationships are validated by pack."""
    values = {}
    for line in Path(memory_inc).read_text().splitlines():
        match = re.match(r"\s*([A-Za-z_]\w*)\s*=\s*(0[xX][0-9a-fA-F]+|\d+)",
                         line.split(";")[0])
        if match:
            values[match.group(1)] = int(match.group(2), 0)
    for name in ("KOS_ROM_IMAGE_SIZE", "KOS_ROM_IMAGE_PAGES",
                 "KOS_ROMFS_FIRST_PAGE", "KOS_ROMFS_PAGE_COUNT",
                 "KOS_ROMFS_WINDOW_SIZE", "KOS_ROMFS_CAPACITY"):
        if name not in values:
            raise LayoutError("%s defines no %s" % (memory_inc, name))
    return values


def placed_rom_bytes(mem, placement, geometry):
    """Translate each emitted byte through its checked contribution to physical ROM.

    Match contribution ownership before applying the zone's page assignment.
    Reject uncovered bytes, aliases and collisions with the recovery store.
    """
    emitted = set()
    result = {}
    for name, (start, size, zone, _) in placement["areas"].items():
        backing = placement["rom_load"].get(zone)
        for address in range(start, start + size):
            if address not in mem:
                continue
            logical = address & 0xFFFF
            slot, offset = divmod(logical, SYSTEM_PAGE)
            if backing is None or slot not in backing["slots"]:
                raise LayoutError(f"{name}: emitted bytes lack ROM backing")
            page = backing["pages"][backing["slots"].index(slot)]
            target = page * SYSTEM_PAGE + offset
            first = geometry["KOS_ROMFS_FIRST_PAGE"]
            beyond = first + geometry["KOS_ROMFS_PAGE_COUNT"]
            if (not 0 <= target < geometry["KOS_ROM_IMAGE_SIZE"] or first <= page < beyond or
                    address in emitted or target in result):
                raise LayoutError(f"{name}: overlapping or unavailable ROM address {target:#x}")
            emitted.add(address)
            result[target] = mem[address]
    if emitted != mem.keys():
        raise LayoutError("linked ROM bytes have no checked contribution")
    for zone in placement.get("boot_zero_zones", ()):
        backing = placement["rom_load"][zone]
        for page in backing["pages"]:
            start = page * SYSTEM_PAGE
            for address in range(start, start + SYSTEM_PAGE):
                result.setdefault(address, 0)
    return result


def crc16(data, crc=0xFFFF):
    """CRC-16/CCITT: polynomial 1021h, unreflected, start FFFFh."""
    return binascii.crc_hqx(bytes(data), crc)


def write_header(image, pages, label=""):
    """Describe the image of `pages` pages in its first page, in place.

    Raises LayoutError when linked bytes occupy the header, the label is too
    long, or the image does not fit between the boot loader and the settings.
    """
    if any(byte != FILL for byte in image[HEADER:HEADER_END]):
        raise LayoutError("linked bytes occupy the image header")
    text = label.encode("ascii")
    if len(text) > HEADER_LABEL_SIZE:
        raise LayoutError("the image label is longer than %d bytes" % HEADER_LABEL_SIZE)
    if not 0 < pages <= MAX_IMAGE_PAGES:
        raise LayoutError("the image has %d pages, more than %d" % (pages, MAX_IMAGE_PAGES))
    crc = crc16(image[HEADER_END:pages * SYSTEM_PAGE])
    image[HEADER:HEADER_END - 2] = (
        HEADER_MAGIC + bytes((HEADER_FORMAT, pages)) + crc.to_bytes(2, "little") +
        bytes(KONAOS_VERSION) + bytes((IOC_LEVEL,)) + text.ljust(HEADER_LABEL_SIZE, b"\0"))
    image[HEADER_END - 2:HEADER_END] = crc16(image[:HEADER_END - 2]).to_bytes(2, "big")


def driver_link_generation(artifacts):
    """Identify the exact checked executable and map, independent of filenames."""
    digests = []
    for suffix in (".ihx", ".map"):
        hashes = [value for name, value in artifacts.items() if name.endswith(suffix)]
        if len(hashes) != 1 or not isinstance(hashes[0], str) or not re.fullmatch("[0-9a-f]{64}", hashes[0]):
            raise LayoutError(f"checked placement needs one {suffix} artifact identity")
        digests.append(bytes.fromhex(hashes[0]))
    return hashlib.sha256(b"KDRV link generation\0" + b"".join(digests)).hexdigest()


def check_driver_store(romfs, placement, memory_inc, *, test_omit_sio=False):
    """Verify the exact driver generation, metadata hashes and manifest order.

    The named fault image carries the normal manifest but omits only its
    SIO record so that reset reaches the loader's missing-driver branch.
    """
    if __package__:
        from tools import romfspack
    else:
        import romfspack
    try:
        _, entries = romfspack.parse_image(romfs, romfspack.load_geometry(memory_inc))
    except romfspack.RomfsError as error:
        raise LayoutError(f"invalid checked driver store: {error}") from error
    generation = driver_link_generation(placement["artifacts"])
    if placement.get("driver_generation") != generation:
        raise LayoutError("driver generation does not identify the checked linked image")
    expected_trailer = bytes.fromhex(generation)
    records = [entry for entry in entries if entry["flags"] == romfspack.FLAG_MOD]
    for entry in records:
        if entry["payload"][-DRIVER_GENERATION_SIZE:] != expected_trailer:
            raise LayoutError(f"{entry['name']}: recovery driver generation differs from the checked linked image")
    expected_modules = placement["driver_blobs"]
    if test_omit_sio:
        systems = {name for name in placement["inputs"] if name.startswith("systems/")}
        if systems != {"systems/console-serial-missing.json"} or "sio.mod" not in expected_modules:
            raise LayoutError("SIO omission requires the checked console-serial-missing test system")
        expected_modules = {name: value for name, value in expected_modules.items()
                            if name != "sio.mod"}
        if any(entry["name"].lower() == "sio.mod" for entry in entries):
            raise LayoutError("missing-SIO fixture recovery must omit sio.mod")
    modules = {entry["name"]: hashlib.sha256(entry["payload"]).hexdigest() for entry in records}
    if modules != expected_modules:
        raise LayoutError("recovery driver bindings do not match the checked linked image")
    manifest = next((entry for entry in entries if entry["name"] == "drivers.man"), None)
    expected = b"".join((name + ".mod").encode("ascii").ljust(romfspack.NAME_SIZE, b"\0")
                        for name in placement["driver_order"])
    if manifest is None or manifest["flags"] != romfspack.FLAG_DATA or manifest["payload"] != expected:
        raise LayoutError("recovery driver manifest differs from the checked selection")


def pack(ihx_text, map_text, romfs, memory_inc, *, placement=None,
         test_omit_sio=False, label=""):
    """Build a physical ROM from a checked link and a recovery store.

    The placement receipt must identify both linked inputs. The vectors,
    assigned ROM backing, and recovery extent are validated before the
    image is returned. ROM holes retain FFh. The missing-SIO flag
    admits only the checked omission fixture. Layout errors are raised
    without writing files.

    Implementation walkthrough:
    1. Authenticate the placement and validate the selected store and vectors.
    2. Apply checked physical backing for every emitted byte.
    3. Validate and append the recovery store in its own ROM extent.
    4. Write the image header. The image ends with the last page of the store.
    """
    # Phase 1: Authenticate the link and check the reset/syscall/IRQ vectors.
    lay = layout(memory_inc)
    if lay["KOS_ROMFS_WINDOW_SIZE"] != SYSTEM_PAGE:
        raise LayoutError("the store window is one 8 KiB page")
    if placement is None or placement.get("format") != "kos-kernel-check/1":
        raise LayoutError("image packing requires a complete checked placement receipt")
    for suffix, content in ((".ihx", ihx_text), (".map", map_text)):
        hashes = [value for name, value in placement["artifacts"].items() if name.endswith(suffix)]
        if hashes != [hashlib.sha256(content.encode()).hexdigest()]:
            raise LayoutError(f"checked placement does not identify this {suffix} artifact")
    if (test_omit_sio or placement.get("driver_order") or
            placement.get("driver_blobs") or placement.get("driver_generation")):
        check_driver_store(romfs, placement, memory_inc,
                           test_omit_sio=test_omit_sio)
    mem = parse_ihx(ihx_text, top=0x100000)
    symbols = parse_map_symbols(map_text)
    verify_rst30_stub(mem, symbols)
    verify_im2_guard(mem, symbols)
    if mem.get(0) != 0xF3:
        raise LayoutError("reset vector must begin with DI")
    if symbols.get("_kos_rst30_end") != RST30_VECTOR + 3:
        raise LayoutError("RST 30h vector must be exactly 3 bytes")

    # Phase 2: Place linked bytes in their assigned physical pages.
    image = bytearray(b"\xFF" * lay["KOS_ROM_IMAGE_SIZE"])
    placed = placed_rom_bytes(mem, placement, lay)
    for address, value in placed.items():
        image[address] = value

    # Phase 3: Bound and copy the recovery extent.
    if not romfs:
        raise LayoutError("recovery.romfs is empty")
    if len(romfs) < ROMFS_HEADER_SIZE:
        raise LayoutError("recovery.romfs is %d bytes, shorter than a ROMFS header" % len(romfs))
    capacity = lay["KOS_ROMFS_CAPACITY"]
    if capacity != lay["KOS_ROMFS_PAGE_COUNT"] * SYSTEM_PAGE:
        raise LayoutError("store capacity is not its pages")
    first = lay["KOS_ROMFS_FIRST_PAGE"] * SYSTEM_PAGE
    if lay["KOS_ROMFS_FIRST_PAGE"] < lay["KOS_ROM_IMAGE_PAGES"] or \
            first + capacity > len(image):
        raise LayoutError("store pages overlap the image or leave the ROM")
    if len(romfs) > capacity:
        raise LayoutError("recovery store is %d bytes, capacity %d"
                          % (len(romfs), capacity))
    image[first:first + len(romfs)] = romfs
    # Phase 4: The header covers everything that a loader has to copy.
    pages = lay["KOS_ROMFS_FIRST_PAGE"] + (len(romfs) + SYSTEM_PAGE - 1) // SYSTEM_PAGE
    if any(address >= pages * SYSTEM_PAGE for address in placed):
        raise LayoutError("linked bytes lie behind the recovery store")
    write_header(image, pages, label)
    return bytes(image), {
        "image_bytes": len(mem),
        "pages": pages,
        "romfs_bytes": len(romfs),
        "romfs_first_page": lay["KOS_ROMFS_FIRST_PAGE"],
        "romfs_last_page": lay["KOS_ROMFS_FIRST_PAGE"] +
        max(0, len(romfs) - 1) // SYSTEM_PAGE,
        "romfs_capacity": capacity,
    }


# Contract: argv contains the IHX, map, recovery, output, memory include,
# and checked placement paths, optionally followed by the missing-SIO flag. Return 2 for arity, 1 for LayoutError, 0 after publication.
# Read/JSON/key errors propagate. Build image and ledger before writing output;
# output BIN is written before sibling .common.json, so a later failure can leave
# a new BIN with old/missing ledger. Writes are neither atomic nor rolled back.
def pack_cli(argv):
    """pack_image.py <ihx> <map> <recovery.romfs> <out.bin>
    <memory.inc> <checked-placement.json> [--test-omit-sio] [--label TEXT]

    Writes the 512 KiB <out.bin> and beside it <out.img>, the pages of the
    image alone, which the boot loader receives and places."""
    # Phase 1: Admit positional paths, then prepare full image and ledger before writes.
    label = ""
    if len(argv) > 2 and argv[-2] == "--label":
        label, argv = argv[-1], argv[:-2]
    test_omit_sio = len(argv) == 7 and argv[6] == "--test-omit-sio"
    if len(argv) != 6 and not test_omit_sio:
        print(pack_cli.__doc__, file=sys.stderr)
        return 2
    ihx_path, map_path, romfs_path, out_path, memory_inc = argv[:5]
    try:
        placement = json.loads(Path(argv[5]).read_text())
        map_file = Path(map_path)
        map_text = map_file.read_text()
        image, facts = pack(Path(ihx_path).read_text(), map_text, Path(romfs_path).read_bytes(),
                            memory_inc, placement=placement,
                            test_omit_sio=test_omit_sio, label=label)
        ledger = common_symbol_ledger(map_text, object_directory=map_file.parent)
    except LayoutError as exc:
        print("pack_image.py: layout error: %s" % exc, file=sys.stderr)
        return 1
    # Phase 2: Publish BIN before ledger; later failure does not roll BIN back.
    Path(out_path).write_bytes(image)
    Path(out_path).with_suffix(".img").write_bytes(image[:facts["pages"] * SYSTEM_PAGE])
    Path(out_path).with_suffix(".common.json").write_text(
        json.dumps(ledger, indent=2) + "\n")
    # Phase 3: Report accepted byte/hash/placement facts after both writes.
    print("pack_image.py: %d bytes, sha256 %s"
          % (len(image), hashlib.sha256(image).hexdigest()))
    print("pack_image.py: image of %d pages, at most %d" % (facts["pages"], MAX_IMAGE_PAGES))
    if test_omit_sio:
        print("pack_image.py: intentional boot refusal fixture, sio.mod omitted")
    print("pack_image.py: romfs %d bytes in ROM pages %02Xh-%02Xh "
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
    """Pack the checked ROM image from command-line paths and return CLI status."""
    return pack_cli(argv[1:])


if __name__ == "__main__":
    sys.exit(main(sys.argv))
