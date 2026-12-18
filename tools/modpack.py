#!/usr/bin/env python3
"""Compose and inspect driver bindings tied to a checked kernel link.

Commands are compose <checked.json> <directory>, validate <file.mod> ...
and dump <file.mod> .... The XL4 parser also serves host link profilers.
"""

import hashlib
import json
import os
import re
import struct
import sys
from pathlib import Path

if os.path.dirname(os.path.abspath(__file__)) not in sys.path:
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pack_image

BOUND_MAGIC = b"KDRV"
HEADER_SIZE = 16
ENDPOINT_SIZE = 8
DEPENDENCY_SIZE = 4
PUBLICATION_SIZE = 20
PUBLICATION_NAME = 16
NO_ENTRY = 0xFFFF
MAX_ENDPOINTS = 8
MAX_DEPENDENCIES = 8
MAX_PUBLICATIONS = 12
# The nucleus `/dev` table's rows for the whole driver set, publications
# and grouping rows together (kernel/vfs/vfs.h VFS_NS_PUB_MAX).
NS_TABLE_ROWS = 16
# Images per set (formats/include/mod.h MOD_MAX_IMAGES): the nucleus
# endpoint table's size.
MAX_IMAGES = 12
# Endpoint flags (formats/include/mod.h MOD_EP_*): bit 0 the re-entrancy
# declaration, bit 1 the release declaration (MOD_EP_RELEASE): the manifest's
# `"release": true` asks the nucleus to tell the endpoint when a handle on
# one of its objects is released; bit 2 the event declaration
# (MOD_EP_EVENTS): the manifest's `"events": true` lets applications
# subscribe to the endpoint's events (SYS_NOTIFY -> KOS_OP_SUBSCRIBE) and
# the driver post them through the bootstrap interface's event_post; bit 3
# the register-ABI handler (MOD_EP_REGISTER), which every endpoint carries:
# the manifest's `"abi"` is "register" (an assembly handler) or "c" (a C
# body behind the shim the link generates).
EP_REENTRANT = 0x01
EP_RELEASE = 0x02
EP_EVENTS = 0x04
EP_REGISTER = 0x08
EP_FLAGS = EP_REENTRANT | EP_RELEASE | EP_EVENTS | EP_REGISTER
# The manifest's endpoint handler forms.
ENDPOINT_ABIS = ("register", "c")
# Dependency declaration flags (the manifest's `optional`): an optional
# dependency that no image in the set exports resolves to endpoint 0.
DEVICE_ROOT = "/dev"
# The filesystem-namespace root: a filesystem driver
# publishes `/fs` itself, so its publication path is the provider root
# rather than a name below DEVICE_ROOT.
FS_ROOT = "/fs"
# The 8-bit protocol types a publication may name (abi/kos/object.h).
TYPES = {
    "SERIAL": 1, "VIDEO": 2, "BLOCK": 3, "INPUT": 4, "IOC": 5,
    "CONSOLE": 6, "FILE": 7, "FS": 8, "SOUND": 9, "TIMER": 10,
    "MOUSE": 11, "JOY": 12,
}
# The boot manifest entry is the ROMFS name field exactly (romfs-format.md,
# formats/include/mod.h).
MANIFEST_ENTRY_SIZE = 24

R_WORD = 0x00
R_ESCAPE_MASK = 0xF0

A_BYTES = 4


class ModError(Exception):
    """Packing or validation failed."""


# --------------------------------------------------------------------------
# .rel parsing (SDCC/sdasz80 XL4 object format)
# --------------------------------------------------------------------------

class Symbol:
    """Mutable parsed symbol row: name, kind(def/ref), value and defining area index.

    Values are retained, not validated/copied; ref rows use area None/value 0.
    Object owns row lifetime; consumers borrow it for layout/relocation."""
    __slots__ = ("name", "kind", "value", "area")

    def __init__(self, name, kind, value, area):
        """Retain name/kind/value/area in slots without validation or ownership transfer."""
        self.name = name
        self.kind = kind          # "def" or "ref"
        self.value = value        # area-relative offset for defs
        self.area = area          # area index for defs, None otherwise


class Area:
    """Mutable object-area descriptor with name, byte size, flags and ordinal index.

    Rows live with their RelObject; flags retain raw XL4 bits, including absolute.
    Constructor retains inputs without schema/range checks."""
    __slots__ = ("name", "size", "flags", "index")

    def __init__(self, name, size, flags, index):
        """Retain name,size,flags,index as parsed area metadata; no validation."""
        self.name = name
        self.size = size
        self.flags = flags
        self.index = index


class Chunk:
    """Mutable paired XL4 T/R payload: area_index,area-relative addr,data,relocs.

    data is retained immutable bytes; relocs retains mutable (mode,rtp,ref_index)
    list. rtp counts from the T address field. Lifetime follows owning RelObject;
    constructor does not check extents or relocation support."""
    __slots__ = ("area_index", "addr", "data", "relocs")

    def __init__(self, area_index, addr, data, relocs):
        """Retain area_index,addr,data,relocs without copying/validation."""
        self.area_index = area_index
        self.addr = addr
        self.data = data
        self.relocs = relocs      # list of (mode, rtp, ref_index)


class RelObject:
    """Mutable parsed object retaining diagnostic path, module and ordered rows.

    areas,symbols,chunks are owned lists populated by parse_rel; path is retained
    text and module starts None. No file handle/resource ownership or implicit read."""
    def __init__(self, path):
        """Retain diagnostic path and initialize empty module/area/symbol/chunk state."""
        self.path = path
        self.module = None
        self.areas = []
        self.symbols = []
        self.chunks = []

    def area_by_name(self, name):
        """Return first borrowed Area whose name matches, otherwise None; no mutation."""
        for area in self.areas:
            if area.name == name:
                return area
        return None


def parse_rel(text, path):
    """Parse borrowed XL4 text and return a newly owned RelObject in file order.

    path supplies diagnostics, not a file read. ModError rejects unsupported radix/
    record kinds, malformed recognized fields, unmatched T/R or declared-count
    mismatches. Some byte conversion/index errors may propagate from helpers.
    Algorithm:
        Track current area and optional header counts while collecting symbols.
        Retain one pending T record until its R pair decodes into a chunk; reject
        unmatched pairs immediately and at EOF. Compare optional area/symbol counts
        only after parsing. Local partial objects are abandoned on error; no files
        or input state change."""
    # Phase 1: Initialize ordered object tables and pending T/R state.
    obj = RelObject(path)
    current_area = None
    pending = None
    header_counts = None

    for lineno, raw in enumerate(text.splitlines(), start=1):
        line = raw.strip()
        if not line:
            continue
        kind = line[0]
        fields = line.split()

        if kind == "X":
            if line != "XL4":
                raise ModError("%s:%d: unsupported radix/address spec %r "
                                "(only XL4)" % (path, lineno, line))
        elif kind == "H":
            # H <areas-hex> areas <globals-hex> global symbols: sdasz80
            # writes both counts in hex (10 areas arrive as "A").
            try:
                header_counts = (int(fields[1], 16), int(fields[3], 16))
            except (IndexError, ValueError):
                raise ModError("%s:%d: malformed header line" % (path, lineno))
        elif kind == "M":
            obj.module = fields[1] if len(fields) > 1 else ""
        elif kind == "O":
            continue
        elif kind == "S":
            if len(fields) < 3 or len(fields[2]) < 4:
                raise ModError("%s:%d: malformed symbol line" % (path, lineno))
            name = fields[1]
            tag = fields[2][:3]
            try:
                value = int(fields[2][3:], 16)
            except ValueError:
                raise ModError("%s:%d: malformed symbol value" % (path, lineno))
            if tag == "Def":
                obj.symbols.append(Symbol(name, "def", value, current_area))
            elif tag == "Ref":
                obj.symbols.append(Symbol(name, "ref", 0, None))
            else:
                raise ModError("%s:%d: unknown symbol kind %r"
                                % (path, lineno, tag))
        elif kind == "A":
            # A <name> size <hex> flags <hex> addr <hex>
            try:
                name = fields[1]
                size = int(fields[3], 16)
                flags = int(fields[5], 16)
            except (IndexError, ValueError):
                raise ModError("%s:%d: malformed area line" % (path, lineno))
            current_area = len(obj.areas)
            obj.areas.append(Area(name, size, flags, current_area))
        # Phase 2: Pair every text record with exactly one relocation record.
        elif kind == "T":
            if pending is not None:
                raise ModError("%s:%d: T line without matching R line"
                                % (path, lineno))
            try:
                values = [int(v, 16) for v in fields[1:]]
            except ValueError:
                raise ModError("%s:%d: malformed data byte" % (path, lineno))
            pending = values
        elif kind == "R":
            if pending is None:
                raise ModError("%s:%d: R line without preceding T line"
                                % (path, lineno))
            try:
                values = [int(v, 16) for v in fields[1:]]
            except ValueError:
                raise ModError("%s:%d: malformed relocation byte"
                                % (path, lineno))
            chunk = decode_chunk(pending, values, path, lineno)
            if chunk is not None:
                obj.chunks.append(chunk)
            pending = None
        else:
            raise ModError("%s:%d: unsupported record %r"
                            % (path, lineno, kind))

    # Phase 3: Refuse incomplete EOF state and mismatching declared row counts.
    if pending is not None:
        raise ModError("%s: trailing T line without R line" % path)

    if header_counts is not None:
        areas, symbols = header_counts
        if areas != len(obj.areas):
            raise ModError("%s: header declares %d areas, found %d"
                            % (path, areas, len(obj.areas)))
        if symbols != len(obj.symbols):
            raise ModError("%s: header declares %d symbols, found %d"
                            % (path, symbols, len(obj.symbols)))
    return obj


def decode_chunk(values, reloc_values, path, lineno):
    """Return Chunk from borrowed T values/R bytes, or None for empty payload.

    path/lineno label errors. Decode four-byte little-endian area-relative address;
    require first R group word/rtp0 identifying area. ModError rejects short address,
    bad/missing header or relocations on empty data; bytes ValueError can propagate.
    Remaining relocation modes are retained for later admission, not applied here."""
    if len(values) < A_BYTES:
        raise ModError("%s:%d: T line shorter than the address field"
                        % (path, lineno))
    addr = (values[0] | (values[1] << 8) | (values[2] << 16) |
            (values[3] << 24))
    data = bytes(values[A_BYTES:])

    groups = decode_relocs(reloc_values, path, lineno)
    if not groups:
        raise ModError("%s:%d: R line without the initial area group"
                        % (path, lineno))

    init_mode, init_rtp, area_index = groups[0]
    if init_mode != R_WORD or init_rtp != 0:
        raise ModError("%s:%d: unsupported chunk header group (mode %02X)"
                        % (path, lineno, init_mode))
    relocs = []
    for mode, rtp, ref in groups[1:]:
        relocs.append((mode, rtp, ref))

    if not data:
        if relocs:
            raise ModError("%s:%d: relocation on an empty data chunk"
                            % (path, lineno))
        return None
    return Chunk(area_index, addr, data, relocs)


def decode_relocs(values, path, lineno):
    """Return (mode,rtp,little_endian_ref) groups from borrowed R values.

    Decode escaped mode when high nibble F; require the following three fields.
    ModError reports truncated mode/group with path/lineno context. No supported-
    mode/range validation or input mutation."""
    groups = []
    pos = 0
    while pos < len(values):
        mode = values[pos]
        if (mode & R_ESCAPE_MASK) == R_ESCAPE_MASK:
            if pos + 1 >= len(values):
                raise ModError("%s:%d: truncated escaped relocation mode"
                                % (path, lineno))
            mode = ((mode & 0x0F) << 8) | values[pos + 1]
            pos += 2
        else:
            pos += 1
        if pos + 3 > len(values):
            raise ModError("%s:%d: truncated relocation group"
                            % (path, lineno))
        rtp = values[pos]
        ref = values[pos + 1] | (values[pos + 2] << 8)
        groups.append((mode, rtp, ref))
        pos += 3
    return groups


def bound_container(driver, generation):
    """Encode a checked driver's binding records and exact link-generation trailer."""
    endpoints = driver["endpoints"]
    dependencies = driver["dependencies"]
    publications = driver["publications"]
    if not 0 < len(endpoints) <= MAX_ENDPOINTS or len(dependencies) > MAX_DEPENDENCIES or \
            len(publications) > MAX_PUBLICATIONS:
        raise ModError("driver binding table exceeds a boot capacity")
    result = bytearray(struct.pack("<4sBBBBHHHH", BOUND_MAGIC, len(endpoints),
                                   len(dependencies), len(publications), driver["bulk"],
                                   driver["boot"], driver["init"], driver["binding"], driver["bulk_size"]))
    for row in endpoints:
        # The register-ABI flag: every endpoint is a channel-call handler.
        if row.get("abi") not in ENDPOINT_ABIS:
            raise ModError(f"endpoint {row['class']}:{row['instance']} has no handler ABI")
        result.extend(struct.pack("<BBBBHH", row["class"], row["instance"], row["version"],
                                  row["flags"] | EP_REGISTER, row["number"], row["dispatch"]))
    for row in dependencies:
        result.extend(struct.pack("<BBH", row["class"], row["instance"], row["number"]))
    for row in publications:
        name = row["name"].encode("ascii")
        if len(name) >= PUBLICATION_NAME or b"\0" in name:
            raise ModError(f"invalid publication name {row['name']!r}")
        result.extend(struct.pack("<16sBBBB", name, row["type"], row["number"], row["object"], 0))
    return bytes(result) + bytes.fromhex(generation)


def compose_bound(args):
    """Write binding files for the complete checked kernel image and selected set."""
    if len(args) != 2:
        raise ModError("compose needs a checked kernel receipt and output directory")
    check = Path(args[0])
    receipt = json.loads(check.read_text())
    if receipt.get("format") != "kos-kernel-check/1" or not receipt.get("drivers"):
        raise ModError("compose needs a complete checked driver binding graph")
    artifacts = receipt["artifacts"]
    try:
        generation = pack_image.driver_link_generation(artifacts)
    except pack_image.LayoutError as error:
        raise ModError(str(error)) from error
    for name, digest in artifacts.items():
        if name.endswith((".ihx", ".map")):
            if Path(name).name != name or hashlib.sha256((check.parent / name).read_bytes()).hexdigest() != digest:
                raise ModError(f"{name}: compose needs the actual checked link artifact")
    if receipt.get("driver_generation") != generation:
        raise ModError("driver generation does not identify the actual checked link")
    target = Path(args[1])
    outputs = {target / (name + ".mod"): bound_container(row, generation)
               for name, row in receipt["drivers"].items()}
    identities = {path.name: hashlib.sha256(blob).hexdigest() for path, blob in outputs.items()}
    if identities != receipt.get("driver_blobs"):
        raise ModError("driver metadata does not match the checked linked record identities")
    target.mkdir(parents=True, exist_ok=True)
    for path, blob in outputs.items():
        temporary = path.with_suffix(".tmp")
        temporary.write_bytes(blob)
        temporary.replace(path)
    return 0


def parse_bound(data, source="<driver binding>"):
    """Decode KDRV metadata and check record shape without admitting a linked set."""
    if len(data) < HEADER_SIZE:
        raise ModError(f"{source}: short driver binding header")
    magic, count, deps, pubs, bulk, boot, init, binding, extent = struct.unpack_from("<4sBBBBHHHH", data)
    if (magic != BOUND_MAGIC or not 0 < count <= MAX_ENDPOINTS or deps > MAX_DEPENDENCIES or
            pubs > MAX_PUBLICATIONS or bulk > 2 or (bulk == 0) != (extent == 0) or
            (bulk and extent > (24576 if bulk == 1 else 8192)) or binding & 0xFC80 or not binding & 7):
        raise ModError(f"{source}: invalid driver binding header")
    endpoint_end = HEADER_SIZE + count * ENDPOINT_SIZE
    dependency_end = endpoint_end + deps * DEPENDENCY_SIZE
    publication_end = dependency_end + pubs * PUBLICATION_SIZE
    if len(data) != publication_end + pack_image.DRIVER_GENERATION_SIZE:
        raise ModError(f"{source}: driver binding extent differs from its counts")
    endpoints = list(struct.iter_unpack("<BBBBHH", data[HEADER_SIZE:endpoint_end]))
    dependencies = list(struct.iter_unpack("<BBH", data[endpoint_end:dependency_end]))
    publications = list(struct.iter_unpack("<16sBBBB", data[dependency_end:publication_end]))
    entries = [entry for entry in (boot, init) if entry != NO_ENTRY]
    entries.extend(row[5] for row in endpoints)
    numbers = {row[4] for row in endpoints}
    if (len(numbers) != count or not all(0 < n <= MAX_IMAGES for n in numbers) or
            any(row[3] & ~EP_FLAGS or not row[3] & EP_REGISTER for row in endpoints) or
            any(row[2] > MAX_IMAGES for row in dependencies) or
            any(not 0x6000 <= entry < 0xA000 for entry in entries)):
        raise ModError(f"{source}: invalid endpoint, dependency or CODE entry")
    if any(not 0 < raw.find(b"\0") < PUBLICATION_NAME or
           any(raw[raw.find(b"\0"):]) or kind == 0 or number not in numbers or flags
           for raw, kind, number, _obj, flags in publications):
        raise ModError(f"{source}: invalid driver publication record")
    return dict(source=os.fspath(source), generation=data[publication_end:].hex(),
                boot=boot, init=init, binding=binding, bulk=bulk,
                bulk_size=extent, endpoints=endpoints, dependencies=dependencies,
                publications=[(raw.split(b"\0", 1)[0].decode("ascii"), kind, number, obj)
                              for raw, kind, number, obj, _flags in publications])


def inspect(args, *, dump):
    """Validate each file in argument order and print its metadata or summary."""
    if not args:
        raise ModError("missing driver binding file")
    for path in args:
        row = parse_bound(Path(path).read_bytes(), path)
        if dump:
            print(json.dumps(row, indent=2))
        else:
            print(f"modpack: {path}: OK ({len(row['endpoints'])} linked endpoint records)")
    return 0


def main(argv):
    """Dispatch a driver binding command and return a shell status."""
    if len(argv) < 2:
        print(__doc__)
        return 2
    command, args = argv[1], argv[2:]
    try:
        if command == "compose":
            return compose_bound(args)
        if command in ("validate", "dump"):
            return inspect(args, dump=command == "dump")
        raise ModError(f"unknown command {command!r}")
    except (ModError, OSError) as exc:
        print("modpack: error: %s" % exc, file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
