#!/usr/bin/env python3
"""exeplace: the Kona Executable placer (architecture 7.2, sdk.md 3).

Places a program larger than its bank: every object module - a program
object or a linked SDK library member - gets a zone (resident, home or a
far segment), and every call that crosses zones goes through a generated
resident veneer.  The placer works on the objects before the link: it
resolves the library members the way sdldz80 does, reads each module's
areas, symbols and relocations, assigns the zones, then writes renamed
copies of the objects, the veneer module and the link script.

The objects are ASxxxx XL4 relocatable files (text, little-endian, 4-byte
addresses):

    H <n> areas <m> global symbols
    M <module>
    S <name> Def<value> | Ref<value>     symbols, indexed in file order
    A <area> size <hex> flags <hex> addr <hex>
    T a0 a1 a2 a3 b0 b1 ...              area offset, then bytes
    R 00 00 i0 i1 (mode pos x0 x1)*      relocations of the T line above:
                                         the area index, then per item the
                                         mode, the byte position in the T
                                         line and the area/symbol index

Usage:
    exeplace.py analyze LINKSCRIPT
    exeplace.py plan LINKSCRIPT [RESIDENT.rel ...] [MODULE=ZONE ...]
                [--declared=MODULE ...] [--headroom=BYTES]
    exeplace.py link LINKSCRIPT OUTDIR STACK [RESIDENT.rel ...] [MODULE=ZONE ...]
                [--declared=MODULE[@CALLER+...] ...] [--headroom=BYTES]
                [--board=mk2 [--zones=SPEC] [--overlays=SPEC]
                 [--datasegs=SPEC] [--stack-top=ADDR] [--private=A.rel:..]]

Code whose address is stored in data (a function pointer in a data or
constant area) is resident with its closure: a pointer may be called from
any zone.  The relocations show it for a program's sources; an SDK library
keeps its tables in its code, so the SDK names the members reached that way
with --declared=MODULE (lib<name>.lib(<member>.rel)).  A pin of such a
module to home or a far segment is refused.  On Zephyr-80 Mk2 a member
declared with the members that call through its pointers
(lib<name>.lib(<member>.rel@<caller>.rel+<caller>.rel)) may be pinned to a
CODE segment: its callers follow it there, and a caller elsewhere or an
address of it taken from another segment is refused.

`link` writes OUTDIR/placed.lk (the link script to run instead), and for a
placed program the rewritten objects, the veneer and area-order modules,
OUTDIR/placement.txt and OUTDIR/placement.json.  A program whose code and
data fit its bank, with nothing pinned, links unchanged: placed.lk is
LINKSCRIPT.

That is the Zephyr-80 placement (architecture 7.2): a veneer names its
zone and target for `kos_vcall`, the SDK's latch trampoline.

With --board=mk2 the placement is Zephyr-80 Mk2's (architecture 7.2.1,
placed_link_mk2): every unit is permanent or in a named segment of the
program's declaration - --zones= (ZONES=, CODE or DATA zones of pages
1-6), --overlays= (OVERLAYS=name@zone, CODE segments), --datasegs=
(DATASEGS=name@zone, bound DATA segments), MODULE=permanent|segment pins,
the bare RESIDENT.rel paths as the PERMANENT= roots, --stack-top=
(STACK_TOP=) and --private= (PRIVATE=: sources pinned to a CODE segment
whose data and constants link in that segment; a reference to them from
outside it is refused).  Permanent units fill every permanent run below the stack;
each segment is linked at its zone base; a call or jump into another CODE
segment takes a veneer {CALL kos_vcall; segment id; target}.  A plain
program that fits links as written; one that does not, with nothing
declared, gets a complete plan (a CODE zone exec=4+2/code and its
overlays).  placement.json carries the declaration, the runs, the
segments, the veneers, the compiler bank table, the fixed run-0 bytes and
the placed objects in link order; the packer reads the segments' bytes
from those objects (exepack.py area_streams).  The Zephyr-80 pin values
resident, home and farN and the far areas _FARn/_DATAn are refused with
their Mk2 spelling.
"""

import json
import os
import re
import subprocess
import sys
from collections import OrderedDict

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import exepack  # noqa: E402  (parse_zones, zone_hit, zone_label)

R_BYTE = 0x01
R_SYM = 0x02
R_PCR = 0x04

# Opcodes whose 16-bit operand is a code target: CALL, JP and their
# conditional forms.  Any other relocated word is an address reference.
CALL_OPS = {0xCD, 0xC4, 0xCC, 0xD4, 0xDC, 0xE4, 0xEC, 0xF4, 0xFC}
JUMP_OPS = {0xC3, 0xC2, 0xCA, 0xD2, 0xDA, 0xE2, 0xEA, 0xF2, 0xFA}

CODE_AREAS = {"_CODE", "_HOME", "_GSINIT", "_GSFINAL", "_CABS"}
DATA_AREAS = {"_DATA", "_INITIALIZED", "_INITIALIZER", "_DABS"}
# A program's constant data (mk/kos.mk compiles its C sources with
# --constseg RCONST): always resident, in the image after the code, since
# a pointer to a string or a table may be read from any zone.
CONST_AREA = "_RCONST"


class PlaceError(Exception):
    pass


class Module(object):
    """One relocatable module: its areas, symbols and references."""

    def __init__(self, name, origin, text):
        self.name = name
        self.origin = origin          # "path" or "lib.lib(member)"
        self.text = text
        self.areas = []               # [name, size, flags]
        self.symbols = []             # [name, defined, area_index, value]
        self.refs = []                # (symbol, kind, from_area)
        self.words = []               # (from_area, target_area) address words
        self.exact_refs = []          # refs classified from exact offsets
        self.code_words = []          # (area index, offset, at) LD rr,#label
        self.bcall_sites = set()      # (area index, at) CALL ___sdcc_bcall_ehl
        self.images = {}              # area index -> {offset: emitted byte}
        self._parse()

    def _parse(self):
        current_area = -1
        images = {}
        last_t = None
        for line in self.text.splitlines():
            if not line:
                continue
            tag = line[0]
            if tag == "A":
                m = re.match(r"A (\S+) size (\S+) flags (\S+)", line)
                self.areas.append([m.group(1), int(m.group(2), 16),
                                   int(m.group(3), 16)])
                current_area = len(self.areas) - 1
                images[current_area] = {}
            elif tag == "S":
                m = re.match(r"S (\S+) (Def|Ref)([0-9A-Fa-f]+)", line)
                defined = m.group(2) == "Def"
                self.symbols.append([m.group(1), defined,
                                     current_area if defined else -1,
                                     int(m.group(3), 16)])
            elif tag == "T":
                last_t = [int(x, 16) for x in line[2:].split()]
            elif tag == "R":
                items = [int(x, 16) for x in line[2:].split()]
                area = items[2] | (items[3] << 8)
                if last_t is None:
                    continue
                base = (last_t[0] | (last_t[1] << 8) |
                        (last_t[2] << 16) | (last_t[3] << 24))
                data = last_t[4:]
                img = images.setdefault(area, {})
                for i, byte in enumerate(data):
                    img[base + i] = byte
                for k in range(4, len(items), 4):
                    mode, pos = items[k], items[k + 1]
                    index = items[k + 2] | (items[k + 3] << 8)
                    if not mode & R_SYM:
                        # An area-relative address word (a function
                        # pointer to a static function has no symbol).
                        # Inside a code area it is an operand or a jump
                        # table of the module itself; anywhere else it is
                        # data holding the address of code.
                        if (not mode & (R_BYTE | R_PCR) and
                                area < len(self.areas) and
                                self.areas[area][0] not in CODE_AREAS and
                                index < len(self.areas)):
                            self.words.append((self.areas[area][0],
                                               self.areas[index][0]))
                        continue
                    symbol = self.symbols[index][0]
                    at = base + pos - 4
                    kind = "byte" if mode & R_BYTE else "addr"
                    if kind == "addr":
                        op = img.get(at - 1)
                        if op in CALL_OPS:
                            kind = "call"
                        elif op in JUMP_OPS:
                            kind = "jump"
                    self.refs.append((symbol, kind,
                                      self.areas[area][0]
                                      if area < len(self.areas) else "?"))
                self._exact(area, base, data, items)
                last_t = None

    def _exact(self, area, base, data, items):
        """The bytes a T line emits, at their exact area offsets, and its
        references classified from them (exact_refs, code_words).  An XL4
        T line carries a byte relocation as its full 4-byte value, of
        which the link emits one byte, so the line's later bytes sit
        three offsets lower than their position in the line."""
        relocs = {}
        for k in range(4, len(items), 4):
            relocs[items[k + 1] - 4] = (items[k], items[k + 2] |
                                        (items[k + 3] << 8))
        img = self.images.setdefault(area, {})
        at, i, fields = base, 0, []
        while i < len(data):
            if i in relocs:
                fields.append((at, relocs[i]))
            img[at] = data[i]
            if i in relocs and relocs[i][0] & R_BYTE:
                i += 4
                at += 1
            else:
                i += 1
                at += 1
        name = self.areas[area][0] if area < len(self.areas) else "?"
        for offset, (mode, index) in fields:
            op = img.get(offset - 1)
            branch = "call" if op in CALL_OPS else (
                "jump" if op in JUMP_OPS else None)
            if not mode & R_SYM:
                if (not mode & (R_BYTE | R_PCR) and branch is None and
                        name in CODE_AREAS and index < len(self.areas) and
                        self.areas[index][0] in CODE_AREAS):
                    # LD rr,#label: the word holds the label's offset.
                    self.code_words.append(
                        (index, img.get(offset, 0) |
                         (img.get(offset + 1, 0) << 8), offset))
                continue
            kind = "relative" if mode & R_PCR else (
                "byte" if mode & R_BYTE else (branch or "addr"))
            if kind == "call" and self.symbols[index][0] == BCALL:
                self.bcall_sites.add((area, offset - 1))
            self.exact_refs.append((self.symbols[index][0], kind, name))

    def static_code_addresses(self):
        """The module's own code labels whose address its code loads as
        a value (a static function's address, LD HL,#fn): [(area, offset)].
        A C switch's own dispatch table is not an escaping address: the
        code loads the table's address (a table of JP instructions, or of
        words naming labels of the module), and the table's words name
        labels of the module.  Nor is a `__banked` call of the module's own
        function (LD HL,#fn; CALL ___sdcc_bcall_ehl): the adapter's target
        operand."""
        out = []
        for index in sorted(set(i for i, _t, _a in self.code_words)):
            fields = dict((at, target) for i, target, at in self.code_words
                          if i == index)
            img = self.images.get(index, {})
            tables = set()
            for target in fields.values():
                if target in fields:
                    at = target
                    while at in fields:
                        tables.add(at)
                        at += 2
            for at, target in sorted(fields.items()):
                if at in tables or target in fields or \
                        img.get(target) == 0xC3:
                    continue
                if img.get(at - 1) == 0x21 and \
                        (index, at + 2) in self.bcall_sites:
                    continue
                out.append((self.areas[index][0], target))
        return out

    def defs(self):
        return [s[0] for s in self.symbols if s[1] and s[0] != ".__.ABS."]

    def undefined(self):
        return [s[0] for s in self.symbols if not s[1]]

    def size(self, kinds):
        return sum(a[1] for a in self.areas if a[0] in kinds)

    def code_size(self):
        return sum(a[1] for a in self.areas
                   if a[0] not in DATA_AREAS and
                   a[0] not in (CONST_AREA, "_KOS_SDK_DATA"))

    def const_size(self):
        return sum(a[1] for a in self.areas if a[0] == CONST_AREA)

    def data_size(self):
        return sum(a[1] for a in self.areas if a[0] in DATA_AREAS)


def read_archive(path):
    """The members of an `ar` archive as (member name, text)."""
    with open(path, "rb") as handle:
        blob = handle.read()
    if not blob.startswith(b"!<arch>\n"):
        raise PlaceError("%s: not an archive" % path)
    pos = 8
    out = []
    longnames = b""
    while pos + 60 <= len(blob):
        header = blob[pos:pos + 60]
        name = header[0:16].decode("latin-1").strip()
        size = int(header[48:58].decode("latin-1").strip())
        body = blob[pos + 60:pos + 60 + size]
        pos += 60 + size + (size & 1)
        if name == "//":
            longnames = body
            continue
        if name in ("/", "/SYM64/"):
            continue
        if re.match(r"^/\d+$", name):
            at = int(name[1:])
            name = longnames[at:longnames.index(b"/", at)].decode("latin-1")
        out.append((name.rstrip("/"), body.decode("latin-1")))
    return out


def unique_members(members):
    """Archive members with distinct names: a second member of the same
    name (libgfx has a C and an assembly gfx_pointer.rel) is named
    <name>#2, so each is its own module."""
    seen = {}
    out = []
    for name, text in members:
        seen[name] = seen.get(name, 0) + 1
        out.append((name if seen[name] == 1 else "%s#%d" % (name, seen[name]),
                    text))
    return out


def parse_link_script(path):
    """(objects, libraries, bases) from an sdldz80 -f script."""
    objects, libraries, bases = [], [], OrderedDict()
    root = os.path.dirname(os.path.abspath(path))
    with open(path) as handle:
        for line in handle:
            line = line.strip()
            if not line or line in ("-n", "-m", "-w", "-e"):
                continue
            if line.startswith("-l "):
                libraries.append(line[3:].strip())
            elif line.startswith("-b "):
                name, value = line[3:].split("=")
                bases[name.strip()] = int(value.strip(), 0)
            elif line.startswith("-"):
                continue
            else:
                objects.append(line)
    return objects, libraries, bases


def resolve(objects, libraries, seeds=()):
    """The modules a link of `objects` + `libraries` takes, in sdldz80's
    way: every object, then library members that define a still-undefined
    symbol, the libraries searched in order and again until nothing more
    resolves."""
    modules = []
    for path in objects:
        with open(path, "rb") as handle:
            text = handle.read().decode("latin-1")
        name = re.search(r"^M (\S+)", text, re.M).group(1)
        modules.append(Module(name, path, text))
    defined = set()
    undefined = set()
    for module in modules:
        defined.update(module.defs())
    for module in modules:
        undefined.update(s for s in module.undefined() if s not in defined)
    undefined.update(s for s in seeds if s not in defined)
    members = [(lib, [Module(re.search(r"^M (\S+)", text, re.M).group(1),
                             "%s(%s)" % (os.path.basename(lib), member),
                             text)
                      for member, text in unique_members(read_archive(lib))])
               for lib in libraries]
    taken = set()
    found = True
    while found:
        found = False
        for lib, mods in members:
            for module in mods:
                if module.origin in taken:
                    continue
                if not any(d in undefined for d in module.defs()):
                    continue
                taken.add(module.origin)
                modules.append(module)
                defined.update(module.defs())
                undefined.difference_update(module.defs())
                undefined.update(s for s in module.undefined()
                                 if s not in defined)
                found = True
    return modules, undefined


def graph(modules):
    """owner: symbol -> module; edges: module -> {module: [kinds]}."""
    owner = {}
    for module in modules:
        for name in module.defs():
            owner[name] = module
    edges = OrderedDict((m.origin, OrderedDict()) for m in modules)
    for module in modules:
        for symbol, kind, _area in module.refs:
            target = owner.get(symbol)
            if target is None or target is module:
                continue
            edges[module.origin].setdefault(target.origin, []).append(
                (symbol, kind))
    return owner, edges


def analyze(script):
    objects, libraries, _bases = parse_link_script(script)
    modules, undefined = resolve(objects, libraries)
    owner, edges = graph(modules)
    code = sum(m.code_size() for m in modules)
    data = sum(m.data_size() for m in modules)
    print("%d modules, code %d, data %d, total %d" %
          (len(modules), code, data, code + data))
    if undefined:
        print("undefined: %s" % " ".join(sorted(undefined)))
    for m in sorted(modules, key=lambda m: -(m.code_size() + m.data_size())):
        kinds = {}
        for target, refs in edges[m.origin].items():
            for _symbol, kind in refs:
                kinds[kind] = kinds.get(kind, 0) + 1
        print("%-34s code %5d data %5d  refs %s" %
              (m.origin, m.code_size(), m.data_size(),
               " ".join("%s:%d" % kv for kv in sorted(kinds.items()))))
    return modules, edges


# --- placement --------------------------------------------------------

# SDK libraries whose data is private: they never hand out a pointer to
# their own state, so that state may follow their code out of the
# resident zone.  Any other data - a program's above all, whose pointers
# go anywhere - is resident (a pointer's flow is not in the relocations).
PRIVATE_DATA_LIBS = ("libgfx.lib(",)

LOW_BASE = 0x0100
APERTURE = 0x8000
HIGH_BASE = 0xC000
STACK_TOP = 0xE000
ZONE_SIZE = 0x4000
FAR_MAX = 4
VENEER_BYTES = 6       # CALL kos_vcall, the zone byte, the target word
# The resident room the fill leaves unused (--headroom=N): the last bytes
# of the zone are not filled with optional code, so a change of a few
# bytes in the SDK or the program does not push the link over.
HEADROOM = 64
SDK_LOW = 0x005D       # _KOS_SDK_DATA before _CODE


class Plan(object):
    """Each unit's zone: a unit is (module origin, "code" | "data").

    `limit` is where the resident zone ends: 8000h, or the base of the
    program's lowest data zone below it.  `high` says whether resident
    data may fill C000h up to the stack (no data zone there)."""

    def __init__(self, limit=APERTURE, high=True):
        self.zone = OrderedDict()
        self.size = OrderedDict()
        self.why = OrderedDict()
        self.limit = limit
        self.high = high

    def used(self, zone, kind=None):
        return sum(self.size[u] for u, z in self.zone.items()
                   if z == zone and (kind is None or u[1] == kind))


def unit_of(module, area):
    if area == CONST_AREA:
        return (module.origin, "const")
    return (module.origin, "data" if area in DATA_AREAS else "code")


def unit_edges(modules, exact=False):
    """unit -> OrderedDict(target unit -> [(symbol, kind)]).  `exact`
    classifies the references from their exact emitted offsets
    (Module.exact_refs)."""
    owner = {}
    for module in modules:
        for name, defined, area, _value in module.symbols:
            if defined and name != ".__.ABS." and 0 <= area < len(module.areas):
                owner[name] = unit_of(module, module.areas[area][0])
    edges = OrderedDict()
    for module in modules:
        for kind in ("code", "data", "const"):
            edges[(module.origin, kind)] = OrderedDict()
        for symbol, kind, from_area in (module.exact_refs if exact
                                        else module.refs):
            target = owner.get(symbol)
            source = unit_of(module, from_area)
            if target is None or target == source:
                continue
            edges[source].setdefault(target, []).append((symbol, kind))
        for from_area, to_area in module.words:
            if to_area in DATA_AREAS or to_area == CONST_AREA:
                continue
            source = unit_of(module, from_area)
            target = (module.origin, "code")
            if source != target:
                edges[source].setdefault(target, []).append((to_area,
                                                             "pointer"))
    return edges


def pointed_units(modules, edges, declared):
    """Code units whose address is stored in data: unit -> why, a list of
    (source unit or None, what).  The address of code may be read from any
    zone, so such code is resident.  A data or constant area holding it is
    seen in the relocations; an SDK library compiled without a constant
    area keeps its tables in its code, so the SDK declares those members
    (`declared`, module origins)."""
    pointed = OrderedDict()
    for source, targets in edges.items():
        if source[1] not in ("data", "const"):
            continue
        for target, refs in targets.items():
            if target[1] == "code":
                pointed.setdefault(target, []).append((source, refs[0][0]))
    known = set(m.origin for m in modules)
    for origin in sorted(declared):
        if origin in known:
            pointed.setdefault((origin, "code"), []).append((None, None))
    return pointed


def pointed_refusal(unit, why, zone):
    source, _what = why[0]
    if source is None:
        by = "the SDK declares it reached through function pointers"
    else:
        by = "function pointers in the %s of %s point at it" % (
            "constants" if source[1] == "const" else "data", source[0])
    return ("%s: pinned to %s, but code reached through a function pointer "
            "is resident (%s)" % (unit[0], zone, by))


def data_split(plan, stack):
    """The resident data units: (high, low).  The largest units fill C000h
    up to the stack (high); the rest follows the resident code below 8000h
    (low)."""
    high_room = STACK_TOP - stack - HIGH_BASE if plan.high else 0
    high, low = [], []
    resident_data = sorted((u for u in plan.size if u[1] == "data" and
                            plan.zone.get(u) == "resident" and plan.size[u]),
                           key=lambda u: (-plan.size[u], u[0]))
    for unit in resident_data:
        if plan.size[unit] <= high_room:
            high.append(unit)
            high_room -= plan.size[unit]
        else:
            low.append(unit)
    return high, low


def resident_ends(plan, stack, nveneers):
    """(end of the resident code, end of its constants, end of the resident
    data below 8000h) for a plan whose cross-zone calls need `nveneers`
    veneers."""
    _high, low = data_split(plan, stack)
    code_end = (LOW_BASE + SDK_LOW + plan.used("resident", "code") +
                VENEER_BYTES * nveneers)
    const_end = code_end + plan.used("resident", "const")
    return code_end, const_end, const_end + sum(plan.size[u] for u in low)


def resident_veneers(plan, edges):
    """The veneers the resident code needs whatever the rest of the
    placement does: one per distinct symbol that a resident unit calls or
    jumps to in code not (yet) resident."""
    symbols = set()
    for source, targets in edges.items():
        if plan.zone.get(source) != "resident" or not plan.size.get(source):
            continue
        for target, refs in targets.items():
            if target[1] != "code" or plan.zone.get(target) == "resident":
                continue
            symbols.update(s for s, kind in refs if kind in ("call", "jump"))
    return len(symbols)


def place(modules, stack, resident_sources, pins, declared=(),
          headroom=HEADROOM):
    """Assign every unit a zone: "resident", "home" or "farN".

    resident_sources: program object paths that are resident roots;
    pins: {module origin: zone}; declared: library members the SDK declares
    reached through function pointers; headroom: the resident bytes the
    optional fill leaves unused.

    The fill counts the veneers each unit it takes creates.  The calls
    between the other zones are known only once the zones are chosen, so a
    result that then misses the headroom is redone with that many bytes
    held back; a resident zone over its size is an error that names the
    pins."""
    reserve = 0
    for _attempt in range(8):
        plan, edges = place_once(modules, stack, resident_sources, pins,
                                 declared, headroom, reserve)
        need, _bad = veneers(plan, edges)
        end = resident_ends(plan, stack, len(need))[2]
        room = plan.limit - end
        filled = [u for u, why in plan.why.items() if why == "room"]
        if room >= headroom or not filled:
            break
        # Hold back the bytes of the veneers the fill could not see.
        unseen = VENEER_BYTES * (len(need) - resident_veneers(plan, edges))
        reserve = max(unseen, reserve + 1)
    if room < 0:
        raise PlaceError(overflow(plan, edges, stack, resident_sources, pins))
    return plan, edges


def overflow(plan, edges, stack, resident_sources, pins):
    need, _bad = veneers(plan, edges)
    code_end, const_end, end = resident_ends(plan, stack, len(need))
    _high, low = data_split(plan, stack)
    kept = [u for u in plan.size if u[1] == "code" and plan.size[u] and
            plan.zone.get(u) == "resident" and
            (pins.get(u[0]) == "resident" or u[0] in resident_sources)]
    lines = ["the resident zone is %d bytes over: code %d, veneers %d (%d), "
             "constants %d, data below %04Xh %d" %
             (end - plan.limit, plan.used("resident", "code"), len(need),
              VENEER_BYTES * len(need), plan.used("resident", "const"),
              plan.limit, sum(plan.size[u] for u in low))]
    if kept:
        lines.append("pinned or handler code, all resident: " + ", ".join(
            "%s (%d)" % (u[0], plan.size[u]) for u in kept))
    lines.append(report(plan, edges, stack))
    return "\n".join(lines)


def place_once(modules, stack, resident_sources, pins, declared, headroom,
               reserve):
    plan = Plan()
    edges = unit_edges(modules)
    pointed = pointed_units(modules, edges, declared)
    for unit, why in pointed.items():
        zone = pins.get(unit[0])
        if zone is not None and zone != "resident":
            raise PlaceError(pointed_refusal(unit, why, zone))
    for module in modules:
        plan.size[(module.origin, "code")] = module.code_size()
        plan.size[(module.origin, "data")] = module.data_size()
        plan.size[(module.origin, "const")] = module.const_size()
        plan.zone[(module.origin, "const")] = "resident"
        plan.why[(module.origin, "const")] = "const"
    # The resident roots and their closure.
    # The runtime (crt0 and libkos) is resident because the trampolines,
    # stubs and event delivery run whatever is mapped; its own calls out
    # (crt0 to main) happen with the aperture closed, so they are not
    # followed.  Handler sources are followed: a handler runs wherever
    # the program was interrupted.  The libkos members in
    # PLACEABLE_RUNTIME are ordinary leaf code (no trampoline, stub or
    # event path runs them), so they place like any library member.
    roots = []
    for module in modules:
        o = module.origin
        if o in PLACEABLE_RUNTIME:
            pass
        elif o.endswith("crt0.rel") or o.startswith("libkos.lib("):
            plan.zone[(o, "code")] = "resident"
            plan.why[(o, "code")] = "runtime"
        elif (o in resident_sources or pins.get(o) == "resident" or
              (o, "code") in pointed):
            roots.append((o, "code"))
    stack_units = list(roots)
    while stack_units:
        unit = stack_units.pop()
        if plan.zone.get(unit) == "resident":
            continue
        if unit not in plan.zone:
            plan.zone[unit] = "resident"
            plan.why[unit] = "root" if unit in roots else "reached"
        elif unit not in roots:
            continue
        for target in edges[unit]:
            if target[1] == "code" and plan.zone.get(target) != "resident":
                stack_units.append(target)
    for unit in pointed:
        if plan.why.get(unit) == "root":
            plan.why[unit] = "function pointer"
    # Data is resident by default.
    for unit in plan.size:
        if unit[1] == "data":
            plan.zone.setdefault(unit, "resident")
            plan.why.setdefault(unit, "data")
    # Data-only archive members still need a code-zone label when rewriting
    # their empty code area; it consumes no resident space.
    for unit, size in plan.size.items():
        if unit[1] == "code" and size == 0:
            plan.zone.setdefault(unit, "resident")
    # Pins.
    for unit in plan.size:
        if unit[1] == "code" and unit not in plan.zone and unit[0] in pins:
            plan.zone[unit] = pins[unit[0]]
            plan.why[unit] = "pin"
    # Free code: resident while it fits with its veneers and the headroom,
    # most-called first; then home and far segments by call affinity.
    callers = {}
    for source, targets in edges.items():
        for target, refs in targets.items():
            callers[target] = callers.get(target, 0) + len(refs)
    free = [u for u in plan.size if u[1] == "code" and u not in plan.zone
            and plan.size[u] > 0]
    def resident_room():
        """The room left below 8000h, the veneers of the resident code
        counted."""
        nveneers = resident_veneers(plan, edges)
        return plan.limit - resident_ends(plan, stack, nveneers)[2]
    for unit in sorted(free, key=lambda u: (-callers.get(u, 0), u[0])):
        plan.zone[unit] = "resident"
        if resident_room() >= headroom + reserve:
            plan.why[unit] = "room"
        else:
            del plan.zone[unit]
    rest = [u for u in free if u not in plan.zone]
    # Group the rest along the call graph: merge the two groups with the
    # most call sites between them while the pair fits one zone.
    weight = {}
    for source, targets in edges.items():
        for target, refs in targets.items():
            if source in rest and target in rest:
                key = tuple(sorted((source, target)))
                weight[key] = weight.get(key, 0) + len(refs)
    # A library places as one unit: its members hand each other pointers
    # to their own constants, which must be visible to all of them.
    group = {u: (u,) for u in rest}
    libraries = OrderedDict()
    for u in rest:
        if ".lib(" in u[0]:
            libraries.setdefault(u[0].split("(")[0], []).append(u)
    for units in libraries.values():
        merged = tuple(sorted(units))
        for u in merged:
            group[u] = merged
    # A group carries the data only its own code touches: that data goes
    # where the group goes, leaving the resident zone to shared state.
    data_users = {}
    for source, targets in edges.items():
        for target in targets:
            if (target[1] == "data" and plan.why.get(target) == "data" and
                    target[0].startswith(PRIVATE_DATA_LIBS)):
                data_users.setdefault(target, set()).add(source)
    def own_data(g):
        members = set(g)
        return [d for d, users in data_users.items()
                if users and users <= members and plan.size[d]]
    def gsize(g):
        return (sum(plan.size[u] for u in g) +
                sum(plan.size[d] for d in own_data(g)))
    while True:
        between = {}
        for (a, b), w in weight.items():
            ga, gb = group[a], group[b]
            if ga != gb:
                key = tuple(sorted((ga, gb)))
                between[key] = between.get(key, 0) + w
        best = None
        for (ga, gb), w in sorted(between.items()):
            if gsize(tuple(sorted(ga + gb))) <= ZONE_SIZE and (
                    best is None or w > best[0]):
                best = (w, ga, gb)
        if best is None:
            break
        merged = tuple(sorted(best[1] + best[2]))
        for u in merged:
            group[u] = merged
    groups = sorted(set(group.values()), key=lambda g: (-gsize(g), g))
    choices = ["home"] + ["far%d" % n for n in range(1, FAR_MAX + 1)]
    for g in groups:
        chosen, score = None, None
        for zone in choices:
            if plan.used(zone) + gsize(g) > ZONE_SIZE:
                continue
            affinity = sum(w for (a, b), w in weight.items()
                           if (a in g and plan.zone.get(b) == zone) or
                           (b in g and plan.zone.get(a) == zone))
            if score is None or affinity > score:
                chosen, score = zone, affinity
        if chosen is None:
            raise PlaceError("a group of %d bytes (%s) fits no zone" %
                             (gsize(g), g[0][0]))
        for u in g:
            plan.zone[u] = chosen
            plan.why[u] = "group %d, affinity %d" % (gsize(g), score)
        for d in own_data(g):
            plan.zone[d] = chosen
            plan.why[d] = "data of its group"
    # Data only one non-resident zone touches may live there (a far
    # segment's BSS, or the home zone), largest first while the resident
    # zone is over.
    def final_room():
        need, _bad = veneers(plan, edges)
        return plan.limit - resident_ends(plan, stack, len(need))[2]
    if final_room() < 0:
        users = {}
        for source, targets in edges.items():
            for target in targets:
                if target[1] == "data":
                    users.setdefault(target, set()).add(plan.zone[source])
        movable = [u for u in plan.size
                   if u[1] == "data" and plan.zone[u] == "resident" and
                   u[0].startswith(PRIVATE_DATA_LIBS) and
                   plan.size[u] and len(users.get(u, ())) == 1 and
                   "resident" not in users[u]]
        for unit in sorted(movable, key=lambda u: (-plan.size[u], u[0])):
            if final_room() >= 0:
                break
            zone = next(iter(users[unit]))
            if plan.used(zone) + plan.size[unit] <= ZONE_SIZE:
                plan.zone[unit] = zone
                plan.why[unit] = "data of %s only" % zone
    return plan, edges


def veneers(plan, edges):
    """The cross-zone calls that need a veneer, and the violations."""
    need, bad = OrderedDict(), []
    for source, targets in edges.items():
        if plan.size.get(source, 0) == 0:
            continue
        zs = plan.zone[source]
        for target, refs in targets.items():
            zt = plan.zone[target]
            if zt == "resident" or zt == zs:
                continue
            for symbol, kind in refs:
                if kind in ("call", "jump") and target[1] == "code":
                    need.setdefault(symbol, zt)
                else:
                    bad.append((source[0], symbol, kind, zs, zt))
    return need, bad


def report(plan, edges, stack):
    out = []
    for zone in ["resident", "home"] + ["far%d" % n for n in range(1, FAR_MAX + 1)]:
        units = [u for u, z in plan.zone.items() if z == zone and plan.size[u]]
        if not units:
            continue
        out.append("%s: code %d, data %d" % (zone, plan.used(zone, "code"),
                                             plan.used(zone, "data")))
        for u in sorted(units, key=lambda u: -plan.size[u]):
            out.append("  %-6d %-4s %-34s %s" % (plan.size[u], u[1], u[0],
                                                plan.why[u]))
    need, bad = veneers(plan, edges)
    end = resident_ends(plan, stack, len(need))[2]
    out.append("resident ends at %05Xh, room %d below %04Xh"
               % (end, plan.limit - end, plan.limit))
    out.append("veneers: %d" % len(need))
    for symbol, zone in need.items():
        out.append("  %s -> %s" % (symbol, zone))
    for item in bad:
        out.append("VIOLATION %s: %s (%s) %s -> %s" % item)
    return "\n".join(out)


# --- the placed link ----------------------------------------------------

CODE_AREA = {"resident": "_CODE", "home": "_ZHOME"}
DATA_AREA = {"home": "_ZHOMEB"}
# libkos members placed like library code rather than kept resident with
# the runtime: the keyboard key decoder (kos/key.h) and its waiting read,
# the sound and real-time wrappers (kos/sound.h, kos/rt.h) and the
# formatted output with its number conversions and the segment query
# (seginfo, blob): leaf calls no trampoline,
# stub, event path or handler runs.
PLACEABLE_RUNTIME = ("libkos.lib(key.rel)", "libkos.lib(key_get.rel)",
                     "libkos.lib(sound.rel)", "libkos.lib(rt.rel)",
                     "libkos.lib(printf.rel)", "libkos.lib(ltoa.rel)",
                     "libkos.lib(ultoa.rel)", "libkos.lib(itoa.rel)",
                     "libkos.lib(seg.rel)")


def zone_code_area(zone):
    return CODE_AREA.get(zone) or "_FAR%s" % zone[3:]


def zone_data_area(zone):
    return DATA_AREA.get(zone) or "_FAR%sB" % zone[3:]


def zone_id(zone):
    return 0 if zone == "home" else int(zone[3:])


def fits_bank(modules, stack, top=STACK_TOP):
    """Whether the program links as one run from 0100h up to the stack."""
    total = sum(m.code_size() + m.data_size() + m.const_size()
                for m in modules)
    return LOW_BASE + SDK_LOW + total <= top - stack


def rewrite(module, zone_code, zone_data, renames):
    """The module's text with its areas renamed for its zones and the
    symbols in `renames` (references through veneers) renamed."""
    out = []
    for line in module.text.splitlines():
        if line.startswith("A "):
            m = re.match(r"A (\S+) (size (\S+) .*)$", line)
            name, rest, size = m.group(1), m.group(2), int(m.group(3), 16)
            if name == "_CODE":
                name = zone_code
            elif name == "_DATA":
                name = zone_data
            elif size and name not in ("_KOS_SDK_DATA", CONST_AREA):
                # _KOS_SDK_DATA is the runtime's fixed low area at 0100h;
                # the constants stay in their resident area.
                raise PlaceError("%s: area %s (%d bytes) cannot be placed"
                                 % (module.origin, name, size))
            line = "A %s %s" % (name, rest)
        elif line.startswith("S "):
            m = re.match(r"S (\S+) (Ref.*)$", line)
            if m and m.group(1) in renames:
                line = "S %s %s" % (renames[m.group(1)], m.group(2))
        out.append(line)
    return "\n".join(out) + "\n"


def veneer_name(symbol):
    return "__vn" + symbol


def assemble(source, workdir):
    subprocess.run(["sdasz80", "-plosgff", source], cwd=workdir, check=True,
                   stdout=subprocess.DEVNULL)
    return os.path.join(workdir, os.path.splitext(
        os.path.basename(source))[0] + ".rel")


def placed_link(script, outdir, stack, resident_sources, pins, pointers=(),
                headroom=HEADROOM):
    objects, libraries, bases = parse_link_script(script)
    modules, _undefined = resolve(objects, libraries)
    os.makedirs(outdir, exist_ok=True)
    lk = os.path.join(outdir, "placed.lk")
    # Hand-declared far code or data (FARn=, DATAn=) keeps its own
    # layout; the placer handles programs written as one bank.
    declared = any(re.match(r"^_(FAR|DATA)\d", area[0]) and area[1]
                   for module in modules for area in module.areas)
    if declared or (fits_bank(modules, stack) and not resident_sources
                    and not pins):
        with open(script) as src, open(lk, "w") as dst:
            dst.write(src.read())
        with open(os.path.join(outdir, "placement.json"), "w") as handle:
            handle.write("null\n")
        return None
    # The veneers call the trampoline: its libkos members join the link
    # (resident, as all of libkos), so the placement counts them.  A
    # placement that needs no veneer links without them.
    with_vcall, _undefined = resolve(objects, libraries, ("kos_vcall",))
    plan, edges = place(with_vcall, stack, resident_sources, pins, pointers,
                        headroom)
    need, bad = veneers(plan, edges)
    modules = with_vcall
    if not need:
        alone, _undefined = resolve(objects, libraries)
        plan_alone, edges_alone = place(alone, stack, resident_sources, pins,
                                        pointers, headroom)
        need_alone, bad_alone = veneers(plan_alone, edges_alone)
        if not need_alone:
            modules, plan, edges, need, bad = (alone, plan_alone,
                                               edges_alone, need_alone,
                                               bad_alone)
    if bad:
        raise PlaceError("\n".join("%s: %s (%s) from %s into %s" % b
                                   for b in bad))
    # Resident data: the largest units fill C000h up to the stack, the
    # rest follows the resident code below 8000h.
    high, low = data_split(plan, stack)
    code_end, const_end, low_end = resident_ends(plan, stack, len(need))
    if low_end > plan.limit:
        raise PlaceError("the resident zone below %04Xh ends at %05Xh"
                         % (plan.limit, low_end))
    # The zones at 8000h in the order their record streams must come out
    # of the link (exepack takes the home zone's first, then the far
    # segments by id).
    zones_used = sorted(set(z for u, z in plan.zone.items()
                            if plan.size[u] and z != "resident"),
                        key=lambda z: zone_id(z))
    # Rewrite every module.
    workdir = os.path.join(outdir, "placed")
    os.makedirs(workdir, exist_ok=True)
    paths = []
    for index, module in enumerate(modules):
        zc = plan.zone[(module.origin, "code")]
        zd = plan.zone[(module.origin, "data")]
        code_area = zone_code_area(zc)
        if zd == "resident":
            data_area = "_DATA" if (module.origin, "data") in high else "_RDATA"
        else:
            data_area = zone_data_area(zd)
        renames = {}
        for symbol, kind, _area in module.refs:
            if symbol in need and need[symbol] != zc:
                renames[symbol] = veneer_name(symbol)
        path = os.path.join(workdir, "%03d_%s.rel" % (index, module.name))
        with open(path, "w") as handle:
            handle.write(rewrite(module, code_area, data_area, renames))
        paths.append(path)
    # The veneers and the area order.
    lines = ["\t.module kos_veneers"]
    if need:
        lines.append("\t.globl kos_vcall")
    for symbol in need:
        lines.append("\t.globl %s" % symbol)
    lines.append("\t.area _CODE")
    for symbol, zone in need.items():
        lines += ["%s::" % veneer_name(symbol), "\tcall\tkos_vcall",
                  "\t.db\t%d" % zone_id(zone), "\t.dw\t%s" % symbol]
    with open(os.path.join(workdir, "veneers.asm"), "w") as handle:
        handle.write("\n".join(lines) + "\n")
    order = ["\t.module kos_place_order", "\t.area _KOS_SDK_DATA",
             "\t.area _CODE", "\t.area %s" % CONST_AREA, "\t.area _RDATA"]
    for zone in zones_used:
        order.append("\t.area %s" % zone_code_area(zone))
        order.append("\t.area %s" % zone_data_area(zone))
    order.append("\t.area _DATA")
    with open(os.path.join(workdir, "order.asm"), "w") as handle:
        handle.write("\n".join(order) + "\n")
    order_rel = assemble("order.asm", workdir)
    veneer_rel = assemble("veneers.asm", workdir)
    # The link script.
    ihx = None
    with open(script) as handle:
        for line in handle:
            if line.startswith("-i "):
                ihx = line.strip()
    out = ["-n", "-m", "-w", ihx,
           "-b _KOS_SDK_DATA = 0x%04X" % LOW_BASE,
           "-b _CODE = 0x%04X" % (LOW_BASE + SDK_LOW),
           "-b %s = 0x%04X" % (CONST_AREA, code_end),
           "-b _RDATA = 0x%04X" % const_end]
    for zone in zones_used:
        code = plan.used(zone, "code")
        out.append("-b %s = 0x%04X" % (zone_code_area(zone), APERTURE))
        out.append("-b %s = 0x%04X" % (zone_data_area(zone), APERTURE + code))
    out.append("-b _DATA = 0x%04X" % HIGH_BASE)
    # sdldz80 writes the IHX records module by module, so the bytes the
    # zones stack at 8000h come out in the order of the modules covering
    # them: list the modules zone by zone (the resident ones, then the
    # home zone, then the far segments by id), the order exepack reads.
    rank = {"resident": -1}
    def zone_rank(path, module):
        zone = plan.zone[(module.origin, "code")]
        data = plan.zone[(module.origin, "data")]
        if zone == "resident" and data != "resident":
            zone = data
        return rank.get(zone, zone_id(zone) if zone != "resident" else -1)
    ordered = [p for _r, _i, p in sorted(
        (zone_rank(p, m), i, p) for i, (p, m) in enumerate(zip(paths, modules)))]
    out += [order_rel] + ordered + [veneer_rel, "-e"]
    with open(lk, "w") as handle:
        handle.write("\n".join(out) + "\n")
    with open(os.path.join(outdir, "placement.txt"), "w") as handle:
        handle.write(report(plan, edges, stack) + "\n")
    segments = [{"id": zone_id(z), "kind": "FAR_CODE",
                 "area": zone_code_area(z), "bss_area": zone_data_area(z)}
                for z in zones_used if z != "home"]
    placement = {"home": "home" in zones_used,
                 "home_area": "_ZHOME", "home_bss_area": "_ZHOMEB",
                 "segments": segments,
                 "objects": [os.path.abspath(p) for p in paths + [veneer_rel]],
                 "zones": {p: plan.zone[(m.origin, "code")]
                           for p, m in zip(paths, modules)}}
    with open(os.path.join(outdir, "placement.json"), "w") as handle:
        json.dump(placement, handle, indent=1)
    return placement


# --- Zephyr-80 Mk2: permanent runs and named segments -----------------------

PAGE = 0x2000
PERMANENT = "permanent"
# The plan an oversized plain program gets: one CODE zone over pages 4-5
# and as many overlays in it as its code needs.
AUTO_ZONES = "exec=4+2/code"
AUTO_SEGMENT = "ovl%d"
BANK_TABLE = "_kos_bank_segments"
BANK_TABLE_BYTES = 8   # SDCC bank ordinal 1..8 -> segment id
# The SDK's __banked adapter, which reads the bank table: a program that
# links it gets the table even with no CODE segment (every ordinal 0).
BCALL = "___sdcc_bcall_ehl"
# crt0's segment start hook (the SDK's mk2/segstart.asm member): a program
# with CODE segments defines it in its veneer module as a jump to the
# view-cache fill, kos_vcall_init, and links without the SDK's RET member.
SEG_START = "kos_seg_start"
SEG_START_BYTES = 3    # JP _kos_vcall_init
# Pin values of the Zephyr-80 layout, refused on Mk2 with their migration.
MK1_ZONES = re.compile(r"^(resident|home|far\d+)$")


class Mk2Plan(object):
    """Where every unit goes on Zephyr-80 Mk2: PERMANENT or a segment
    name.  `segments`: OrderedDict name -> exepack.parse_segments row;
    `runs`: the permanent intervals [start, end) below the stack base,
    outside every zone."""

    def __init__(self, zones, segments, stack, stack_top, auto=False):
        self.zones = zones
        self.segments = OrderedDict((s["name"], s) for s in segments)
        self.stack = stack
        self.stack_top = stack_top
        self.auto = auto
        self.runs = permanent_runs(zones, stack_top - stack)
        self.where = OrderedDict()
        self.size = OrderedDict()
        self.why = OrderedDict()
        self.run = {}
        self.bcall = False
        # Bytes between the SDK low area and the program's CODEBASE= (a
        # program that reserves 015Dh-CODEBASE for itself).
        self.code_gap = _code_gap[0]

    def used(self, where, kind=None):
        return sum(self.size[u] for u, w in self.where.items()
                   if w == where and (kind is None or u[1] == kind))

    def segment_kind(self, where):
        return None if where == PERMANENT else self.segments[where]["kind"]

    def data_only(self, where):
        return where != PERMANENT and \
            bool(self.segments[where].get("data_only"))


def permanent_runs(zones, stack_base):
    """The permanent intervals of pages 0-6: [start, end) from 0100h up to
    the stack base, cut by the zones."""
    zoned = set()
    for zone in zones or ():
        zoned.update(range(zone["first"], zone["first"] + zone["pages"]))
    runs = []
    for page in range(7):
        start = max(page * PAGE, LOW_BASE)
        end = min((page + 1) * PAGE, stack_base)
        if page in zoned or start >= end:
            continue
        if runs and runs[-1][1] == start:
            runs[-1][1] = end
        else:
            runs.append([start, end])
    return [tuple(r) for r in runs]


def banked_calls(modules):
    """{(module origin, symbol)}: the `__banked` call targets a module
    names.  SDCC calls one as LD E,#b_<fn>; LD HL,#_fn; CALL
    ___sdcc_bcall_ehl: the address operand is the call's target, handed
    to the SDK's banked adapter with the bank ordinal, not an escaping
    pointer."""
    out = set()
    for module in modules:
        refs = set(symbol for symbol, _kind, _area in module.exact_refs)
        for symbol in refs:
            if ("b" + symbol) in refs:
                out.add((module.origin, symbol))
    return out


def held_members(declared, pins, plan):
    """The SDK-declared pointer members a pin holds in a CODE segment:
    origin -> (segment, callers).  A member the SDK declares with the
    members that call through its pointers (MEMBER@CALLER+CALLER) may be
    pinned to a CODE segment: its pointers are then called only from
    that segment, with its callers (mk2_place_once proves it)."""
    held = OrderedDict()
    for origin, callers in getattr(declared, "items", lambda: ())():
        where = pins.get(origin)
        if callers and where in plan.segments and \
                code_segment(plan.segments[where]):
            held[origin] = (where, callers)
    return held


def mk2_roots(modules, edges, declared, permanent_sources, pins,
              held=()):
    """The permanent roots: unit -> why.  The runtime (crt0 and libkos
    outside PLACEABLE_RUNTIME), the PERMANENT= sources and pins, and
    every code unit whose address is a value: stored in data, declared by
    the SDK (KOS_POINTER_MEMBERS), named by another module's code as an
    operand (LD rr,#fn) or, in a program source, a static label loaded
    the same way.  A member `held` in a segment is no root: its declared
    callers share its segment and an address of it taken from another
    segment is refused (mk2_veneers)."""
    roots = OrderedDict()
    for module in modules:
        o = module.origin
        if o in PLACEABLE_RUNTIME:
            continue
        if o.endswith("crt0.rel") or o.startswith("libkos.lib("):
            roots[(o, "code")] = "runtime"
    for module in modules:
        o = module.origin
        if o in permanent_sources:
            roots.setdefault((o, "code"), "PERMANENT= source")
        elif pins.get(o) == PERMANENT:
            roots.setdefault((o, "code"), "pinned permanent")
    for unit, why in pointed_units(modules, edges, declared).items():
        source, what = why[0]
        roots.setdefault(unit, "the SDK declares it reached through "
                         "function pointers" if source is None else
                         "function pointers in the %s of %s name %s" % (
                             "constants" if source[1] == "const" else
                             "data", source[0], what))
    banked = banked_calls(modules)
    for source, targets in edges.items():
        if source[1] != "code":
            continue
        for target, refs in targets.items():
            if target[1] != "code":
                continue
            for symbol, kind in refs:
                if (source[0], symbol) in banked:
                    continue
                if kind == "addr" and target[0] not in held and \
                        not symbol.startswith(("s__", "l__")):
                    roots.setdefault(target, "%s takes the address of %s"
                                     % (source[0], symbol))
    for module in modules:
        if ".lib(" in module.origin:
            continue
        taken = module.static_code_addresses()
        if taken:
            area, offset = taken[0]
            roots.setdefault((module.origin, "code"),
                             "its code loads the address of its own label "
                             "%s+%04Xh as a value" % (area, offset))
    return roots


def mk2_closure(roots, edges):
    """The permanent closure: unit -> the root it is reached from.  The
    runtime's calls out (crt0 to main) are not followed: they run with
    the default mapping."""
    reach = OrderedDict()
    stack = [(u, u) for u, why in roots.items()]
    while stack:
        unit, root = stack.pop()
        if unit in reach:
            continue
        reach[unit] = root
        if roots.get(unit) == "runtime":
            continue
        for target in edges.get(unit, {}):
            if target[1] == "code" and target not in reach:
                stack.append((target, root))
    return reach


def run_areas(index, last):
    """(code, const, data) area names of permanent run `index`; the last
    run's data is the image's BSS tail `_DATA`."""
    if index == 0:
        code, const, data = "_CODE", CONST_AREA, "_RDATA"
    else:
        code, const, data = ("_PCODE%d" % index, "_PCONST%d" % index,
                             "_PDATA%d" % index)
    return code, const, "_DATA" if index == last else data


def segment_areas(segment):
    if segment["kind"] == "CODE":
        return "_XSEG%d" % segment["id"], "_XSEG%dB" % segment["id"]
    return "_DSEG%d" % segment["id"], "_DSEG%dB" % segment["id"]


# The CODEBASE= gap of the link being placed (placed_link_mk2 sets it).
_code_gap = [0]


def code_segment(segment):
    """A CODE segment that holds code (not a data-only one)."""
    return segment["kind"] == "CODE" and not segment.get("data_only")


def has_code_segments(plan):
    return any(code_segment(s) for s in plan.segments.values())


def links_bcall(modules):
    """Whether the link takes the SDK's __banked adapter."""
    return any(BCALL in m.defs() for m in modules)


def fixed_bytes(plan, nveneers):
    """The generated bytes in run 0: the SDK low area, the veneers, the
    compiler bank table (CODE segments or the __banked adapter linked)
    and the segment start hook (CODE segments)."""
    table = BANK_TABLE_BYTES if (has_code_segments(plan) or
                                 plan.bcall) else 0
    hook = SEG_START_BYTES if has_code_segments(plan) else 0
    return (SDK_LOW + plan.code_gap + VENEER_BYTES * nveneers + table +
            hook)


def pack_runs(plan, nveneers, reserve=0):
    """Assign the permanent units to the runs: {unit: run index}, or None
    when they do not fit.  The runtime goes first into run 0 (crt0's
    entry starts _CODE); the rest first-fit, largest first."""
    free = [end - start for start, end in plan.runs]
    if not free:
        return None
    free[0] -= fixed_bytes(plan, nveneers) + reserve
    if free[0] < 0:
        return None
    units = [u for u, w in plan.where.items()
             if w == PERMANENT and plan.size[u]]
    first = [u for u in units if plan.why.get(u) == "runtime"]
    rest = sorted((u for u in units if u not in first),
                  key=lambda u: (-plan.size[u], u))
    out = {}
    for unit in first + rest:
        for index in range(1 if unit in first else len(free)):
            if plan.size[unit] <= free[index]:
                free[index] -= plan.size[unit]
                out[unit] = index
                break
        else:
            return None
    return out


def mk2_veneers(plan, edges):
    """The veneers and the violations of a plan.  need: symbol -> target
    segment; bad: (source unit, symbol, kind, from, to, why).  A
    `__banked` call goes through the SDK's banked adapter with its bank
    ordinal and needs no veneer."""
    need, bad = OrderedDict(), []
    banked = getattr(plan, "banked", set())
    for source, targets in edges.items():
        if not plan.size.get(source):
            continue
        ws = plan.where[source]
        for target, refs in targets.items():
            wt = plan.where[target]
            if wt == PERMANENT or wt == ws:
                continue
            tkind = plan.segment_kind(wt)
            for symbol, kind in refs:
                if kind == "byte" and symbol.startswith("b_"):
                    continue    # a bank ordinal, an absolute constant
                if plan.data_only(wt):
                    if kind in ("call", "jump", "relative"):
                        bad.append((source, symbol, kind, ws, wt,
                                    "a %s into data-only segment '%s': it "
                                    "holds no code" % (kind, wt)))
                    continue    # the program ENTERs its view to read it
                if (tkind == "CODE" and target[1] == "code" and
                        source[1] == "code" and kind in ("call", "jump")):
                    need.setdefault(symbol, wt)
                elif (tkind == "CODE" and target[1] == "code" and
                      source[1] == "code" and (source[0], symbol) in banked):
                    continue
                elif (tkind == "DATA" and
                      (ws == PERMANENT or plan.segment_kind(ws) == "CODE")
                      and source[1] == "code"):
                    continue    # code reads a bound DATA segment's view
                elif tkind == "CODE" and kind == "relative":
                    bad.append((source, symbol, kind, ws, wt,
                                "a relative branch (JR/DJNZ) cannot go "
                                "through a veneer: use CALL or JP"))
                elif tkind == "CODE" and target[1] == "code":
                    bad.append((source, symbol, kind, ws, wt,
                                "an address of code in a segment: a "
                                "code address that escapes is permanent"))
                else:
                    bad.append((source, symbol, kind, ws, wt,
                                "a %s address into segment '%s' from %s"
                                % ("data" if target[1] != "code" else
                                   "code", wt, ws)))
    return need, bad


def describe_bad(item):
    source, symbol, kind, ws, wt, why = item
    return ("%s (%s, %s): %s %s from %s into %s: %s"
            % (source[0], source[1], ws, kind, symbol, ws, wt, why))


def mk2_report(plan, edges, runs_of=None):
    out = []
    need, bad = mk2_veneers(plan, edges)
    if runs_of is None:
        runs_of = pack_runs(plan, len(need)) or {}
    out.append("stack %d bytes at %04Xh-%04Xh"
               % (plan.stack, plan.stack_top - plan.stack,
                  plan.stack_top - 1))
    for index, (start, end) in enumerate(plan.runs):
        units = [u for u, r in runs_of.items() if r == index]
        used = sum(plan.size[u] for u in units) + (
            fixed_bytes(plan, len(need)) if index == 0 else 0)
        out.append("permanent run %d %04Xh-%04Xh: %d of %d bytes, room %d"
                   % (index, start, end - 1, used, end - start,
                      end - start - used))
        for u in sorted(units, key=lambda u: (-plan.size[u], u)):
            out.append("  %-6d %-5s %-34s %s" % (plan.size[u], u[1], u[0],
                                                 plan.why.get(u, "")))
    for name, segment in plan.segments.items():
        units = [u for u, w in plan.where.items()
                 if w == name and plan.size[u]]
        out.append("segment %d '%s' %s in zone %d at %04Xh: %d of %d bytes"
                   % (segment["id"], name, segment["kind"] + (
                       " data-only" if segment.get("data_only") else ""),
                      segment["zone"],
                      segment["base"], plan.used(name), segment["width"]))
        for u in sorted(units, key=lambda u: (-plan.size[u], u)):
            out.append("  %-6d %-5s %-34s %s" % (plan.size[u], u[1], u[0],
                                                 plan.why.get(u, "")))
    out.append("veneers: %d" % len(need))
    for symbol, where in need.items():
        out.append("  %s -> %d '%s'" % (symbol, plan.segments[where]["id"],
                                         where))
    for item in bad:
        out.append("VIOLATION " + describe_bad(item))
    return "\n".join(out)


def mk2_place(modules, stack, stack_top, zones, segments, permanent_sources,
              pins, declared=(), headroom=HEADROOM, auto=False, private=()):
    """Place every unit on Zephyr-80 Mk2.  Returns (plan, edges)."""
    reserve = 0
    for _attempt in range(8):
        plan, edges = mk2_place_once(modules, stack, stack_top, zones,
                                     segments, permanent_sources, pins,
                                     declared, headroom, reserve, auto,
                                     private)
        need, _bad = mk2_veneers(plan, edges)
        filled = [u for u, why in plan.why.items() if why == "room"]
        if pack_runs(plan, len(need), headroom) is not None or not filled:
            break
        reserve += VENEER_BYTES * max(1, len(need) // 4)
    if pack_runs(plan, len(need)) is None:
        raise PlaceError(mk2_overflow(plan, edges, len(need)))
    return plan, edges


def mk2_overflow(plan, edges, nveneers):
    room = sum(end - start for start, end in plan.runs)
    used = plan.used(PERMANENT) + fixed_bytes(plan, nveneers)
    kept = [u for u in plan.size if plan.where.get(u) == PERMANENT and
            plan.size[u] and plan.why.get(u) not in ("room", "data", "const")]
    lines = ["the permanent image does not fit: %d bytes (code %d, "
             "constants %d, data %d, veneers %d (%d), SDK area %d) in %d "
             "bytes of permanent runs %s"
             % (used, plan.used(PERMANENT, "code"),
                plan.used(PERMANENT, "const"), plan.used(PERMANENT, "data"),
                nveneers, VENEER_BYTES * nveneers, SDK_LOW, room,
                ", ".join("%04Xh-%04Xh" % (s, e - 1) for s, e in plan.runs))]
    largest = max((plan.size[u] for u in plan.size
                   if plan.where.get(u) == PERMANENT), default=0)
    lines.append("largest permanent unit %d bytes; the stack is %d bytes "
                 "below %04Xh" % (largest, plan.stack, plan.stack_top))
    if kept:
        lines.append("mandatory permanent code: " + ", ".join(
            "%s (%d, %s)" % (u[0], plan.size[u], plan.why[u])
            for u in kept[:12]) + (" ..." if len(kept) > 12 else ""))
    return "\n".join(lines)


def mk2_place_once(modules, stack, stack_top, zones, segments,
                   permanent_sources, pins, declared, headroom, reserve,
                   auto, private=()):
    plan = Mk2Plan(zones, segments, stack, stack_top, auto)
    plan.banked = banked_calls(modules)
    plan.bcall = links_bcall(modules)
    edges = unit_edges(modules, exact=True)
    for module in modules:
        for kind, size in (("code", module.code_size()),
                           ("data", module.data_size()),
                           ("const", module.const_size())):
            plan.size[(module.origin, kind)] = size
    known = set(m.origin for m in modules)
    for origin, where in pins.items():
        if origin not in known:
            raise PlaceError("PLACE=%s=%s: the link has no module %s"
                             % (origin, where, origin))
        if where == PERMANENT or where in plan.segments:
            continue
        if MK1_ZONES.match(where):
            raise PlaceError(migration_pin(origin, where))
        raise PlaceError("PLACE=%s=%s names no declared segment (%s)"
                             % (origin, where, ", ".join(
                                 [PERMANENT] + list(plan.segments))))
    held = held_members(declared, pins, plan)
    roots = mk2_roots(modules, edges,
                      [d for d in declared if d not in held],
                      permanent_sources, pins, held)
    reach = mk2_closure(roots, edges)
    for unit, root in reach.items():
        plan.where[unit] = PERMANENT
        plan.why[unit] = roots[unit] if unit == root else \
            "reached from %s (%s)" % (root[0], roots[root])
        where = pins.get(unit[0])
        if where not in (None, PERMANENT) and plan.size[unit]:
            raise PlaceError(
                "%s: pinned to segment '%s', but its code is permanent: %s"
                % (unit[0], where, plan.why[unit]))
    # Bound DATA segments: their sources' constants and zeroed objects.
    for origin, where in pins.items():
        if where == PERMANENT or code_segment(plan.segments[where]):
            continue
        if plan.size[(origin, "code")]:
            raise PlaceError("%s: pinned to %s segment '%s', but it holds "
                             "%d bytes of code; a DATASEGS source holds "
                             "const tables and zeroed objects only"
                             % (origin, "data-only" if plan.data_only(where)
                                else "DATA", where,
                                plan.size[(origin, "code")]))
        for kind in ("const", "data", "code"):
            plan.where[(origin, kind)] = where
            plan.why[(origin, kind)] = "pin"
    for unit in plan.size:
        if unit[1] in ("const", "data") and unit not in plan.where:
            plan.where[unit] = PERMANENT
            plan.why[unit] = unit[1]
        elif unit[1] == "code" and not plan.size[unit]:
            plan.where.setdefault(unit, PERMANENT)
    for unit in plan.size:
        if unit[1] == "code" and unit not in plan.where and \
                pins.get(unit[0]) not in (None, PERMANENT):
            plan.where[unit] = pins[unit[0]]
            plan.why[unit] = "pin"
    # A held pointer member's declared callers follow it into its segment.
    for origin, (where, callers) in held.items():
        for caller in callers:
            unit = (caller, "code")
            if plan.size.get(unit) and unit not in plan.where:
                plan.where[unit] = where
                plan.why[unit] = "calls through the pointers of %s" % origin
    # PRIVATE= sources: their data and constants follow their pinned CODE
    # segment (checked against every referrer once all code is placed).
    for origin in private:
        if origin not in known:
            raise PlaceError("PRIVATE=%s: the link has no module %s"
                             % (origin, origin))
        where = pins.get(origin)
        if where in (None, PERMANENT) or \
                not code_segment(plan.segments[where]) or \
                plan.data_only(where):
            raise PlaceError("PRIVATE=%s: the source is not pinned to a "
                             "CODE segment (PLACE=%s=<overlay>)"
                             % (origin, origin))
        for kind in ("const", "data"):
            plan.where[(origin, kind)] = where
            plan.why[(origin, kind)] = "private to %s" % where
    # Free code: permanent while it fits with its veneers and the
    # headroom, most-called first.
    callers = {}
    for source, targets in edges.items():
        for target, refs in targets.items():
            callers[target] = callers.get(target, 0) + len(refs)
    free = [u for u in plan.size if u[1] == "code" and u not in plan.where]
    for unit in sorted(free, key=lambda u: (-callers.get(u, 0), u[0])):
        plan.where[unit] = PERMANENT
        if pack_runs(plan, fill_veneers(plan, edges),
                     headroom + reserve) is not None:
            plan.why[unit] = "room"
        else:
            del plan.where[unit]
    for name, segment in plan.segments.items():
        if plan.used(name) > segment["width"]:
            units = sorted((u for u, w in plan.where.items()
                            if w == name and plan.size[u]),
                           key=lambda u: -plan.size[u])
            raise PlaceError(
                "segment '%s' holds %d bytes, over its %d-byte zone %s: %s"
                % (name, plan.used(name), segment["width"],
                   zone_name(plan, segment), ", ".join(
                       "%s %s (%d)" % (u[0], u[1], plan.size[u])
                       for u in units)))
    rest = [u for u in free if u not in plan.where]
    if rest and not has_code_segments(plan) and not auto:
        raise PlaceError(
            "%d bytes of code do not fit the permanent runs (%s) and the "
            "program declares no CODE segment: declare a CODE zone and "
            "OVERLAYS= (an explicit layout gains no implicit zone)\n%s"
            % (sum(plan.size[u] for u in rest), ", ".join(
                "%04Xh-%04Xh" % (s, e - 1) for s, e in plan.runs),
               mk2_overflow(plan, edges, 0)))
    assign_segments(plan, edges, rest)
    for origin in private:
        for source, targets in sorted(edges.items()):
            for target, refs in targets.items():
                if target[0] == origin and target[1] in ("const", "data") \
                        and plan.where[source] != plan.where[target]:
                    raise PlaceError(
                        "PRIVATE=%s: %s %s refers to its %s symbol %s, "
                        "outside segment '%s' (%s)"
                        % (origin, source[0], source[1], target[1],
                           refs[0][0], plan.where[target],
                           plan.where[source]))
    for origin, (where, callers) in held.items():
        for caller in callers:
            unit = (caller, "code")
            if plan.size.get(unit) and plan.where[unit] != where:
                raise PlaceError(
                    "%s: pinned to segment '%s', but %s calls through its "
                    "pointers from %s (%s)"
                    % (origin, where, caller, plan.where[unit],
                       plan.why.get(unit, "")))
    # Data only one segment's code touches, of a library whose data is
    # private, may move into that segment while the permanent image is
    # over.
    need, _bad = mk2_veneers(plan, edges)
    if pack_runs(plan, len(need)) is None:
        users = {}
        for source, targets in edges.items():
            for target in targets:
                if target[1] == "data":
                    users.setdefault(target, set()).add(plan.where[source])
        movable = [u for u in plan.size
                   if u[1] == "data" and plan.where[u] == PERMANENT and
                   u[0].startswith(PRIVATE_DATA_LIBS) and plan.size[u] and
                   len(users.get(u, ())) == 1 and
                   PERMANENT not in users[u] and
                   plan.segment_kind(next(iter(users[u]))) == "CODE"]
        for unit in sorted(movable, key=lambda u: (-plan.size[u], u[0])):
            need, _bad = mk2_veneers(plan, edges)
            if pack_runs(plan, len(need)) is not None:
                break
            where = next(iter(users[unit]))
            if plan.used(where) + plan.size[unit] <= \
                    plan.segments[where]["width"]:
                plan.where[unit] = where
                plan.why[unit] = "data of %s only" % where
    return plan, edges


def fill_veneers(plan, edges):
    """The veneers the permanent code needs whatever the rest of the
    placement does: one per distinct symbol it calls or jumps to in code
    not (yet) permanent."""
    symbols = set()
    for source, targets in edges.items():
        if plan.where.get(source) != PERMANENT or not plan.size.get(source):
            continue
        for target, refs in targets.items():
            if target[1] != "code" or plan.where.get(target) == PERMANENT:
                continue
            symbols.update(s for s, kind in refs if kind in ("call", "jump"))
    return len(symbols)


def assign_segments(plan, edges, rest):
    """Group the code that is not permanent along the call graph and give
    each group a CODE segment by call affinity; an automatic plan adds
    overlays as it needs them."""
    weight = {}
    for source, targets in edges.items():
        for target, refs in targets.items():
            if source in rest and target in rest:
                key = tuple(sorted((source, target)))
                weight[key] = weight.get(key, 0) + len(refs)
    group = {u: (u,) for u in rest}
    libraries = OrderedDict()
    for u in rest:
        if ".lib(" in u[0]:
            libraries.setdefault(u[0].split("(")[0], []).append(u)
    for units in libraries.values():
        merged = tuple(sorted(units))
        for u in merged:
            group[u] = merged
    data_users = {}
    for source, targets in edges.items():
        for target in targets:
            if (target[1] == "data" and plan.why.get(target) == "data" and
                    target[0].startswith(PRIVATE_DATA_LIBS)):
                data_users.setdefault(target, set()).add(source)

    def own_data(g):
        members = set(g)
        return [d for d, users in data_users.items()
                if users and users <= members and plan.size[d]]

    def gsize(g):
        return (sum(plan.size[u] for u in g) +
                sum(plan.size[d] for d in own_data(g)))
    code_widths = [s["width"] for s in plan.segments.values()
                   if code_segment(s)]
    if plan.auto:
        code_widths.append(plan.zones[0]["pages"] * PAGE)
    limit = max(code_widths or [0])
    while True:
        between = {}
        for (a, b), w in weight.items():
            ga, gb = group[a], group[b]
            if ga != gb:
                key = tuple(sorted((ga, gb)))
                between[key] = between.get(key, 0) + w
        best = None
        for (ga, gb), w in sorted(between.items()):
            if gsize(tuple(sorted(ga + gb))) <= limit and (
                    best is None or w > best[0]):
                best = (w, ga, gb)
        if best is None:
            break
        merged = tuple(sorted(best[1] + best[2]))
        for u in merged:
            group[u] = merged
    groups = sorted(set(group.values()), key=lambda g: (-gsize(g), g))
    for g in groups:
        chosen, score = None, None
        for name, segment in plan.segments.items():
            if not code_segment(segment) or \
                    plan.used(name) + gsize(g) > segment["width"]:
                continue
            affinity = sum(w for (a, b), w in weight.items()
                           if (a in g and plan.where.get(b) == name) or
                           (b in g and plan.where.get(a) == name))
            if score is None or affinity > score:
                chosen, score = name, affinity
        if chosen is None and plan.auto and len(plan.segments) < \
                exepack.MAX_SEGMENTS and gsize(g) <= limit:
            zone = plan.zones[0]
            chosen = AUTO_SEGMENT % (len(plan.segments) + 1)
            plan.segments[chosen] = {
                "id": len(plan.segments) + 1, "name": chosen,
                "kind": "CODE", "zone": zone["id"],
                "base": zone["first"] * PAGE, "width": zone["pages"] * PAGE}
            score = 0
        if chosen is None:
            raise PlaceError(
                "a group of %d bytes (%s) fits no CODE segment: %s"
                % (gsize(g), ", ".join(u[0] for u in g[:4]), ", ".join(
                    "'%s' %d of %d" % (n, plan.used(n), s["width"])
                    for n, s in plan.segments.items()
                    if code_segment(s)) or "none declared"))
        for u in g:
            plan.where[u] = chosen
            plan.why[u] = "group %d, affinity %d" % (gsize(g), score)
        for d in own_data(g):
            plan.where[d] = chosen
            plan.why[d] = "data of its group"


def migration_pin(origin, where):
    if where == "resident":
        return ("%s=resident is the Zephyr-80 layout: on Zephyr-80 Mk2 write "
                "PLACE=%s=permanent (or PERMANENT=<source>)" % (origin,
                                                               origin))
    return ("%s=%s is the Zephyr-80 layout (home/far segments at 8000h): on "
            "Zephyr-80 Mk2 declare a CODE zone and a named overlay, e.g. "
            "ZONES=exec=4+2/code OVERLAYS=%s@exec PLACE=%s=%s"
            % (origin, where, where, origin, where))


def rewrite_mk2(module, areas, renames, ordinal=None):
    """The module's text with its _CODE, _RCONST and _DATA areas renamed
    (`areas`: {old: new}), the references in `renames` renamed, and, for
    a module of CODE segment `ordinal`, every `__banked` bank symbol
    b_<fn> set to that ordinal."""
    out = []
    for line in module.text.splitlines():
        if line.startswith("A "):
            m = re.match(r"A (\S+) (size (\S+) .*)$", line)
            name, rest, size = m.group(1), m.group(2), int(m.group(3), 16)
            if name in areas:
                name = areas[name]
            elif size and name != "_KOS_SDK_DATA":
                raise PlaceError("%s: area %s (%d bytes) cannot be placed"
                                 % (module.origin, name, size))
            line = "A %s %s" % (name, rest)
        elif line.startswith("S "):
            m = re.match(r"S (\S+) (Ref.*)$", line)
            if m and m.group(1) in renames:
                line = "S %s %s" % (renames[m.group(1)], m.group(2))
            m = re.match(r"S (b_\S+) Def([0-9A-Fa-f]+)$", line)
            if m and ordinal is not None:
                line = "S %s Def%08X" % (m.group(1), ordinal)
        out.append(line)
    return "\n".join(out) + "\n"


def mk2_declaration(plan, pins, permanent_sources):
    """The complete build declaration of a plan, as the options."""
    zones = ":".join("%s=%d+%d/%s" % (z["name"], z["first"], z["pages"],
                                      z["use"]) for z in plan.zones)
    overlays = ":".join("%s@%s" % (n, zone_name(plan, s))
                        for n, s in plan.segments.items()
                        if code_segment(s))
    datasegs = ":".join("%s@%s" % (n, zone_name(plan, s))
                        for n, s in plan.segments.items()
                        if not code_segment(s))
    place = ":".join("%s=%s" % (unit_name(u[0]), w) for _s, _i, u, w in sorted(
        (plan.segments[w]["id"], i, u, w)
        for i, (u, w) in enumerate(plan.where.items())
        if u[1] == "code" and w != PERMANENT and
        (plan.size[u] or plan.size[(u[0], "const")] or
         (plan.data_only(w) and plan.size[(u[0], "data")]))))
    return OrderedDict([("ZONES", zones), ("OVERLAYS", overlays),
                        ("DATASEGS", datasegs), ("PLACE", place),
                        ("STACK", plan.stack),
                        ("STACK_TOP", "0x%04X" % plan.stack_top)])


def unit_name(origin):
    """A module as a PLACE= item names it: a program source by its object
    name, a library member as lib<name>.lib(<member>.rel)."""
    return origin if ".lib(" in origin else os.path.basename(origin)


def zone_name(plan, segment):
    return [z["name"] for z in plan.zones if z["id"] == segment["zone"]][0]


def write_text(path, text):
    """Write a generated file only when its text changes."""
    return exepack.write_if_changed(path, text)


def assemble_once(source, workdir, text):
    """Write and assemble `source` unless its text and object are
    unchanged."""
    path = os.path.join(workdir, source)
    rel = os.path.splitext(path)[0] + ".rel"
    if write_text(path, text) or not os.path.exists(rel):
        assemble(source, workdir)
    return rel


def placed_link_mk2(script, outdir, stack, permanent_sources, pins,
                    pointers=(), headroom=HEADROOM, zones=(), overlays="",
                    datasegs="", stack_top=exepack.STACK_TOP, private=()):
    """The Zephyr-80 Mk2 placed link (docs/sdk.md 3): every unit
    permanent or in a declared segment, the permanent units in the
    permanent runs below the stack, each segment linked at its zone base,
    a veneer for each call that crosses segments.  Writes OUTDIR/placed.lk,
    placement.json and placement.txt; a program that fits one permanent
    run with nothing declared links as written (placement.json null)."""
    objects, libraries, bases_in = parse_link_script(script)
    _code_gap[0] = max(0, bases_in.get("_CODE", LOW_BASE + SDK_LOW) -
                       (LOW_BASE + SDK_LOW))
    try:
        return _placed_link_mk2(script, outdir, stack, permanent_sources,
                                pins, pointers, headroom, zones, overlays,
                                datasegs, stack_top, objects, libraries,
                                private)
    finally:
        _code_gap[0] = 0


def _placed_link_mk2(script, outdir, stack, permanent_sources, pins,
                     pointers, headroom, zones, overlays, datasegs,
                     stack_top, objects, libraries, private):
    modules, undefined = resolve(objects, libraries)
    undefined = [u for u in undefined if not u.startswith(("s__", "l__"))
                 and u != BANK_TABLE]
    if undefined:
        raise PlaceError("unresolved references (no object or library "
                         "member defines them): %s"
                         % " ".join(sorted(undefined)[:8]))
    os.makedirs(outdir, exist_ok=True)
    lk = os.path.join(outdir, "placed.lk")
    for module in modules:
        for area in module.areas:
            if re.match(r"^_(FAR|DATA)\d", area[0]) and area[1]:
                raise PlaceError(
                    "%s: area %s is the Zephyr-80 far layout (FARn=/DATAn="
                    "); on Zephyr-80 Mk2 declare OVERLAYS=/DATASEGS= and "
                    "PLACE= the source" % (module.origin, area[0]))
    exepack.check_stack(zones, stack_top, stack)
    segments = exepack.parse_segments(overlays, datasegs, zones)
    declared_any = bool(zones or segments or pins or permanent_sources)
    stack_base = stack_top - stack
    if not declared_any and fits_bank(modules, stack, stack_top):
        with open(script) as src:
            text = src.read()
        if links_bcall(modules):
            # Every __banked definition is permanent (ordinal 0): the
            # adapter's table, all zero, before the libraries.
            workdir = os.path.join(outdir, "placed")
            os.makedirs(workdir, exist_ok=True)
            table = assemble_once("banktable.asm", workdir, "\n".join([
                "\t.module kos_bank_table", "\t.area _CODE",
                "%s::" % BANK_TABLE,
                "\t.db\t" + ", ".join(["0"] * BANK_TABLE_BYTES)]) + "\n")
            lines = text.splitlines()
            at = next((i for i, line in enumerate(lines)
                       if line.startswith("-l ") or line == "-e"),
                      len(lines))
            text = "\n".join(lines[:at] + [table] + lines[at:]) + "\n"
        write_text(lk, text)
        write_text(os.path.join(outdir, "placement.json"), "null\n")
        return None
    auto = not zones and not segments and not any(
        w != PERMANENT for w in pins.values())
    if auto and permanent_runs((), stack_base) and fits_permanent(
            modules, stack, stack_top, permanent_sources, pins, pointers,
            headroom):
        geometry = ((), [])
    elif auto:
        geometry = (exepack.parse_zones(AUTO_ZONES), [])
    else:
        geometry = (zones, segments)
    with_vcall, _undefined = resolve(objects, libraries, ("kos_vcall",))
    plan, edges = mk2_place(with_vcall, stack, stack_top, geometry[0],
                            geometry[1], permanent_sources, pins, pointers,
                            headroom, auto and bool(geometry[0]), private)
    need, bad = mk2_veneers(plan, edges)
    modules = with_vcall
    if not need and not has_code_segments(plan):
        alone, _undefined = resolve(objects, libraries)
        plan2, edges2 = mk2_place(alone, stack, stack_top, geometry[0],
                                  geometry[1], permanent_sources, pins,
                                  pointers, headroom,
                                  auto and bool(geometry[0]), private)
        need2, bad2 = mk2_veneers(plan2, edges2)
        if not need2:
            modules, plan, edges, need, bad = alone, plan2, edges2, need2, bad2
    if bad:
        raise PlaceError("\n".join(describe_bad(b) for b in bad))
    runs_of = pack_runs(plan, len(need))
    last = max([r for r in runs_of.values()] or [0])
    # Run bases: each run's code, then its constants, then its data.
    bases = OrderedDict()
    run_info = []
    fixed = fixed_bytes(plan, len(need))
    for index, (start, end) in enumerate(plan.runs):
        code_a, const_a, data_a = run_areas(index, last)
        units = [u for u, r in runs_of.items() if r == index]
        code = sum(plan.size[u] for u in units if u[1] == "code")
        const = sum(plan.size[u] for u in units if u[1] == "const")
        data = sum(plan.size[u] for u in units if u[1] == "data")
        low = SDK_LOW + plan.code_gap if index == 0 else 0
        at = start + low
        bases[code_a] = at
        code_total = code + (fixed - low if index == 0 else 0)
        bases[const_a] = at + code_total
        bases[data_a] = at + code_total + const
        run_info.append(OrderedDict([
            ("index", index), ("start", start), ("end", end),
            ("code_area", code_a), ("const_area", const_a),
            ("data_area", data_a), ("code", code_total), ("const", const),
            ("data", data), ("room", end - start - low -
                                     code_total - const - data)]))
        if index == last:
            break
    seg_info = []
    for name, segment in plan.segments.items():
        area, bss = segment_areas(segment)
        image_kinds = ("code", "const", "data") if \
            segment.get("data_only") else ("code", "const")
        code = sum(plan.size[u] for u, w in plan.where.items()
                   if w == name and u[1] in image_kinds)
        data = sum(plan.size[u] for u, w in plan.where.items()
                   if w == name and u[1] not in image_kinds)
        bases[area] = segment["base"]
        bases[bss] = segment["base"] + code
        seg_info.append(OrderedDict([
            ("id", segment["id"]), ("name", name),
            ("kind", segment["kind"]), ("zone", segment["zone"]),
            ("zone_name", zone_name(plan, segment)),
            ("base", segment["base"]), ("width", segment["width"]),
            ("area", area), ("bss_area", bss), ("image", code),
            ("bss", data), ("room", segment["width"] - code - data),
            ("ordinal", segment["id"] if code_segment(segment)
             else None),
            ("data_only", bool(segment.get("data_only"))),
            ("modules", [u[0] for u, w in plan.where.items()
                         if w == name and u[1] == "code" and
                         (plan.size[u] or plan.size[(u[0], "const")] or
                          plan.size[(u[0], "data")])])]))
    # A data-only segment's sources link in PLACE= order.
    pinned = [o for o, w in pins.items() if plan.data_only(w)]
    slots = [i for i, m in enumerate(modules) if m.origin in pinned]
    ordered = sorted((modules[i] for i in slots),
                     key=lambda m: pinned.index(m.origin))
    modules = list(modules)
    for i, module in zip(slots, ordered):
        modules[i] = module
    workdir = os.path.join(outdir, "placed")
    os.makedirs(workdir, exist_ok=True)
    paths = []
    hook = has_code_segments(plan)
    for index, module in enumerate(modules):
        o = module.origin
        if hook and SEG_START in module.defs():
            continue
        wc = plan.where[(o, "code")]
        areas = {}
        for kind, old in (("code", "_CODE"), ("const", CONST_AREA),
                          ("data", "_DATA")):
            where = plan.where[(o, kind)]
            if where == PERMANENT:
                names = run_areas(runs_of.get((o, kind), 0), last)
                areas[old] = names[("code", "const", "data").index(kind)]
            else:
                a, b = segment_areas(plan.segments[where])
                areas[old] = b if kind == "data" and \
                    not plan.data_only(where) else a
        renames = {}
        for symbol, _kind, _area in module.refs:
            if symbol in need and need[symbol] != wc:
                renames[symbol] = veneer_name(symbol)
        ordinal = (plan.segments[wc]["id"] if wc != PERMANENT and
                   code_segment(plan.segments[wc]) else None)
        path = os.path.join(workdir, "%03d_%s.rel" % (index, module.name))
        write_text(path, rewrite_mk2(module, areas, renames, ordinal))
        paths.append(path)
    lines = ["\t.module kos_veneers"]
    if need:
        lines.append("\t.globl kos_vcall")
    for symbol in need:
        lines.append("\t.globl %s" % symbol)
    lines.append("\t.area _CODE")
    veneer_list = []
    for symbol, where in need.items():
        sid = plan.segments[where]["id"]
        lines += ["%s::" % veneer_name(symbol), "\tcall\tkos_vcall",
                  "\t.db\t%d" % sid, "\t.dw\t%s" % symbol]
        veneer_list.append(OrderedDict([("veneer", veneer_name(symbol)),
                                        ("target", symbol),
                                        ("segment", sid),
                                        ("segment_name", where)]))
    table = [0] * BANK_TABLE_BYTES
    for segment in plan.segments.values():
        if code_segment(segment):
            table[segment["id"] - 1] = segment["id"]
    if hook or plan.bcall:
        lines += ["%s::" % BANK_TABLE,
                  "\t.db\t" + ", ".join(str(t) for t in table)]
    if hook:
        lines += ["\t.globl _kos_vcall_init", "%s::" % SEG_START,
                  "\tjp\t_kos_vcall_init"]
    veneer_rel = assemble_once("veneers.asm", workdir,
                               "\n".join(lines) + "\n")
    order = ["\t.module kos_place_order", "\t.area _KOS_SDK_DATA"]
    for info in run_info:
        order += ["\t.area %s" % info[k]
                  for k in ("code_area", "const_area", "data_area")]
    for info in seg_info:
        order += ["\t.area %s" % info["area"], "\t.area %s" % info["bss_area"]]
    order_rel = assemble_once("order.asm", workdir, "\n".join(order) + "\n")
    ihx = None
    with open(script) as handle:
        for line in handle:
            if line.startswith("-i "):
                ihx = line.strip()
    out = ["-n", "-m", "-w", ihx, "-b _KOS_SDK_DATA = 0x%04X" % LOW_BASE]
    out += ["-b %s = 0x%04X" % (a, b) for a, b in bases.items()]
    link_objects = [order_rel] + paths + [veneer_rel]
    out += link_objects + ["-e"]
    write_text(lk, "\n".join(out) + "\n")
    write_text(os.path.join(outdir, "placement.txt"),
               "declaration: %s\n" % " ".join(
                   "%s=%s" % kv for kv in mk2_declaration(
                       plan, pins, permanent_sources).items() if kv[1]) +
               mk2_report(plan, edges, runs_of) + "\n")
    placement = OrderedDict([
        ("board", "mk2"), ("auto", plan.auto),
        ("declaration", mk2_declaration(plan, pins, permanent_sources)),
        ("stack", plan.stack), ("stack_top", plan.stack_top),
        ("zones", plan.zones), ("runs", run_info), ("segments", seg_info),
        ("veneers", veneer_list),
        ("bank_table", OrderedDict([("symbol", BANK_TABLE),
                                    ("ordinal_to_segment", table)])),
        ("fixed", OrderedDict([("sdk_low", SDK_LOW),
                               ("veneer_bytes", VENEER_BYTES),
                               ("veneers", len(need)),
                               ("code_gap", plan.code_gap),
                               ("bank_table_bytes",
                                BANK_TABLE_BYTES if (hook or plan.bcall)
                                else 0),
                               ("seg_start_bytes",
                                SEG_START_BYTES if hook else 0),
                               ("run0", fixed)])),
        ("objects", [os.path.abspath(p) for p in link_objects]),
        ("units", OrderedDict((p, plan.where[(m.origin, "code")])
                              for p, m in zip(paths, modules)))])
    write_text(os.path.join(outdir, "placement.json"),
               json.dumps(placement, indent=1) + "\n")
    return placement


def fits_permanent(modules, stack, stack_top, permanent_sources, pins,
                   pointers, headroom):
    """Whether a plain program fits one permanent run with no zone."""
    plan = Mk2Plan((), [], stack, stack_top)
    for module in modules:
        for kind, size in (("code", module.code_size()),
                           ("data", module.data_size()),
                           ("const", module.const_size())):
            plan.size[(module.origin, kind)] = size
            plan.where[(module.origin, kind)] = PERMANENT
    return pack_runs(plan, 0) is not None


def mk2_area_segment(area):
    """(kind, id) of a placed Mk2 area's segment, or None if permanent."""
    m = re.match(r"^_(X|D)SEG(\d)B?$", area)
    if not m:
        return None
    return ("CODE" if m.group(1) == "X" else "DATA", int(m.group(2)))


def area_zone(area):
    """The zone a placed area belongs to, or None for an unplaced one."""
    if area in ("_CODE", CONST_AREA, "_RDATA", "_DATA", "_KOS_SDK_DATA"):
        return "resident"
    if area in ("_ZHOME", "_ZHOMEB"):
        return "home"
    m = re.match(r"^_FAR(\d)B?$", area)
    return "far" + m.group(1) if m else None


def verify(paths, board="mk1", data_only=()):
    """The link rule over placed objects: a reference is direct only to a
    resident (Mk2: permanent) target or within its own zone (Mk2:
    segment); Mk2 code may also read a bound DATA segment, and any module
    may address a data-only CODE segment (ids `data_only`) other than by a
    call or jump.  The veneer
    module is the sanctioned crossing.  Returns the violations, empty when
    it holds."""
    modules = []
    for path in paths:
        with open(path, "rb") as handle:
            text = handle.read().decode("latin-1")
        modules.append(Module(re.search(r"^M (\S+)", text, re.M).group(1),
                              path, text))
    where = mk2_area_segment if board == "mk2" else area_zone
    banked = banked_calls(modules)
    owner = {}
    for module in modules:
        for name, defined, area, _value in module.symbols:
            if defined and name != ".__.ABS." and 0 <= area < len(module.areas):
                owner[name] = where(module.areas[area][0])
    problems = []
    for module in modules:
        if module.name == "kos_veneers":
            continue
        for symbol, kind, from_area in (module.exact_refs if board == "mk2"
                                        else module.refs):
            if symbol not in owner:
                continue
            source, target = where(from_area), owner[symbol]
            if board == "mk2":
                if target is None or target == source or \
                        (module.origin, symbol) in banked:
                    continue
                if target[0] == "DATA" and (source is None or
                                            source[0] == "CODE") and \
                        from_area not in DATA_AREAS:
                    continue
                if target[0] == "CODE" and target[1] in data_only and \
                        kind not in ("call", "jump", "relative"):
                    continue
                problems.append("%s: %s %s from %s into %s segment %d"
                                % (module.name, kind, symbol,
                                   "permanent" if source is None else
                                   "%s segment %d" % source,
                                   target[0], target[1]))
                continue
            if source is None or target is None:
                continue
            if target != "resident" and target != source:
                problems.append("%s: %s %s from %s into %s"
                                % (module.name, kind, symbol, source, target))
    return problems


def option_args(args):
    """({name: value} of the --NAME=VALUE options zones, overlays,
    datasegs, stack-top, private and board, the other arguments)."""
    keys = ("--zones=", "--overlays=", "--datasegs=", "--stack-top=",
            "--private=", "--board=")
    opts = {}
    rest = []
    for arg in args:
        for key in keys:
            if arg.startswith(key):
                if key == "--private=" and key[2:-1] in opts:
                    opts["private"] += ":" + arg[len(key):]
                else:
                    opts[key[2:-1]] = arg[len(key):]
                break
        else:
            rest.append(arg)
    return opts, rest


def declared_member(item):
    """(origin, callers) of a --declared= item: MODULE, or
    MODULE@CALLER+CALLER naming the modules that call through its
    pointers; in the library form lib<name>.lib(<member>@<caller>+...)
    the callers are members of the same library."""
    m = re.match(r"^(.*\.lib)\((.*)\)$", item)
    lib, body = (m.group(1), m.group(2)) if m else (None, item)
    member, _at, callers = body.partition("@")
    names = [c for c in callers.split("+") if c]
    if lib is None:
        return member, tuple(names)
    return ("%s(%s)" % (lib, member),
            tuple("%s(%s)" % (lib, c) for c in names))


def split_args(args):
    """(resident sources, pins, declared members, headroom) from the
    trailing arguments: PATH, MODULE=ZONE, --declared=MODULE[@CALLERS]
    and --headroom=BYTES.  The declared members are {origin: callers}."""
    declared = OrderedDict(declared_member(a[len("--declared="):])
                           for a in args if a.startswith("--declared="))
    heads = [a for a in args if a.startswith("--headroom=")]
    headroom = int(heads[-1][len("--headroom="):], 0) if heads else HEADROOM
    rest = [a for a in args if not a.startswith(("--declared=",
                                                 "--headroom="))]
    return (set(a for a in rest if "=" not in a),
            dict(a.split("=", 1) for a in rest if "=" in a), declared,
            headroom)


def main(argv):
    if len(argv) == 3 and argv[1] == "analyze":
        analyze(argv[2])
        return 0
    if len(argv) >= 5 and argv[1] == "link":
        try:
            opts, rest = option_args(argv[5:])
            sources, pins, pointers, headroom = split_args(rest)
            if opts.get("board", "mk1") == "mk2":
                zones = exepack.parse_zones(opts.get("zones", ""))
                placed_link_mk2(argv[2], argv[3], int(argv[4], 0), sources,
                                pins, pointers, headroom, zones,
                                opts.get("overlays", ""),
                                opts.get("datasegs", ""),
                                int(opts.get("stack-top", "0xE000"), 0),
                                [p for p in opts.get("private", "").split(":")
                                 if p])
            else:
                if set(opts) - {"board"}:
                    raise PlaceError("--%s= is Zephyr-80 Mk2 only" %
                                     sorted(set(opts) - {"board"})[0])
                placed_link(argv[2], argv[3], int(argv[4], 0), sources,
                            pins, pointers, headroom)
        except (PlaceError, exepack.ExeError) as exc:
            sys.stderr.write("exeplace: %s\n" % exc)
            return 1
        return 0
    if len(argv) >= 3 and argv[1] == "plan":
        objects, libraries, _bases = parse_link_script(argv[2])
        modules, _undefined = resolve(objects, libraries)
        resident, pins, declared, headroom = split_args(argv[3:])
        try:
            plan, edges = place(modules, 1024, resident, pins, declared,
                                headroom)
        except PlaceError as exc:
            sys.stderr.write("exeplace: %s\n" % exc)
            return 1
        print(report(plan, edges, 1024))
        return 0
    sys.stderr.write(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
