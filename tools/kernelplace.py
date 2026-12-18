#!/usr/bin/env python3
"""Plan, link and check kernel objects from the residency declaration.

The front end compiles C into its declared sections and leaves assembly sections
intact. It checks each actual contribution, relocation and gate contract against
the linked image. No phase rewrites objects or synthesizes call veneers.
"""

import argparse
from collections import Counter, defaultdict
from dataclasses import dataclass
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys

if __package__:
    from tools import exeplace, ihx, mapcheck, systemgen
else:
    import exeplace
    import ihx
    import mapcheck
    import systemgen


ROOT = Path(__file__).resolve().parents[1]
CONFIG = ROOT / "config/residency.json"
MEMORY = ROOT / "platform/zephyr80/private/memory.inc"
HARDWARE = ROOT / "platform/zephyr80/public/hardware.inc"
VIEW_LAYOUT = ROOT / "kernel/memory/view_layout.inc"
VIEW_CORE = ROOT / "kernel/memory/view_core.inc"
ABS = 8
AREA_LINE = re.compile(r"^A (\S+) size \S+ flags \S+ addr (\S+)$", re.M)
LIST_BYTES = r"(?:[ rpsu*][0-9A-F]{2})+"
LIST_INSN = re.compile(
    r"^\s*([0-9A-F]{8})(" + LIST_BYTES + r")\s+\[\s*\d+\]\s+\d+\s+(\w+)\b")
LIST_DATA = re.compile(
    r"^\s*([0-9A-F]{8})(" + LIST_BYTES + r")\s+\d+\s+\.(?:d[bw]|byte|word|asci[iz]|str[z]?|fcb|fdb)\b",
    re.I)
LIST_MORE = re.compile(r"^ {12}(" + LIST_BYTES + r")\s*$")



class PlacementError(ValueError):
    """A declaration, object, binding or linked image failed admission."""


def require(condition, message):
    """Raise PlacementError with the offending placement detail on false."""
    if not condition:
        raise PlacementError(message)


def sha(path):
    """Return the SHA-256 of the artifact at path."""
    return hashlib.sha256(path.read_bytes()).hexdigest()


def dump(value):
    """Serialize a plan or check report deterministically for sealing."""
    return json.dumps(value, sort_keys=True, indent=2) + "\n"


def word(value, constants):
    """Resolve a literal or platform name with an optional literal offset."""
    if isinstance(value, int):
        return value
    base, plus, offset = value.partition("+")
    number = constants[base] if base in constants else int(base, 0)
    return number + (int(offset, 0) if plus else 0)


def unique_dict(rows):
    """Reject repeated JSON keys before object declarations can be overwritten."""
    result = {}
    for name, value in rows:
        require(name not in result, f"duplicate declaration key {name}")
        result[name] = value
    return result


def numeric_inputs():
    """Read the actual assembler-visible platform constants for both DAT banks."""
    return (mapcheck.parse_inc(MEMORY) | mapcheck.parse_inc(HARDWARE) |
            mapcheck.parse_inc(MEMORY.with_name("irq.inc")))


def production_driver_objects(data, spec, system):
    """Append declared objects for exactly the driver's selected system set.

    Driver variants may share a source file. Selection comes from the same
    system document used by the recovery store generator.
    """
    declared = data.get("driver_objects", {})
    config = ROOT / "systems" / (system + ".json")
    require(config.parent == ROOT / "systems" and config.is_file(),
            f"{system}: unknown system selection")
    selection, _ = systemgen.load_system(config)
    names = [Path(item).name for item in selection["drivers"]]
    require(len(names) == len(set(names)), f"{system}: duplicate driver selection")
    owners = {}
    for item, name in zip(selection["drivers"], names, strict=True):
        selection_key = item if item in declared else name
        require(selection_key in declared, f"{system}: {item} has no native driver placement")
        owners[name] = declared[selection_key]
    objects = [obj for owner in owners.values() for obj in owner]
    composition = data["driver_composition"]
    result = dict(spec, objects=spec["objects"] + objects, driver_objects=objects,
                  sections=spec.get("sections", []) + composition["sections"])
    for field in ("zones", "contexts", "packed"):
        result[field] = spec.get(field, {}) | composition[field]
    # Keep the link geometry and binding encodings stable, but back only
    # zones owned by objects selected for this image.
    section_zones = {row[0]: row[1] for row in composition["sections"]}
    active = {section_zones[area] for name in objects
              for area in data["objects"][name]["sections"]}
    result["rom_load"] = spec.get("rom_load", {}) | {
        name: pages for name, pages in composition["rom_load"].items() if name in active}
    result["bootstrap"] = dict(
        spec["bootstrap"], reserve=spec["bootstrap"]["reserve"] + sorted(active),
        objects=[row for row in composition["objects"] if row[1] in active])
    result["driver_bindings"] = composition["providers"]
    result["providers"] = spec.get("providers", {}) | {
        name: row for name, row in result["driver_bindings"].items() if row["driver_zone"] in active}
    result["driver_owners"] = owners
    manifests = []
    inputs = [config]
    for item, name in zip(selection["drivers"], names, strict=True):
        source = Path(systemgen.find_manifest(str(ROOT), item))
        manifest = systemgen.load_driver(source, name)
        manifest["path"] = str(source.relative_to(ROOT))
        manifests.append((name, manifest))
        inputs.append(source)
    result["driver_manifests"] = dict(systemgen.resolve_set(system, manifests))
    result["driver_order"] = names
    result["roots"] = list(spec.get("roots", ())) + [
        row for row in composition["roots"] if row["owner"] in objects]
    result["driver_callbacks"] = {key: row for key, row in spec.get("driver_callbacks", {}).items()
                                  if key.partition(":")[0] in result["objects"]}
    for key in ("code_data", "data_sites", "writers"):
        result[key] = {site: row for site, row in spec.get(key, {}).items()
                       if site.partition(":")[0] in result["objects"]}
    return result, inputs


def load_plan(config, profile, *, system=None, ioc_phase=False):
    """Resolve object, region and context declarations against platform constants.

    Reject repeated ownership, invalid slot/backing assignments and omitted spaces
    before compiling. Borrow the input file. The returned dictionary is JSON-ready.
    """
    config = config.resolve()
    data = json.loads(config.read_text(), object_pairs_hook=unique_dict)["kernel"]
    constants = numeric_inputs() | mapcheck.parse_inc(VIEW_LAYOUT) | mapcheck.parse_inc(VIEW_CORE)
    page = constants["KOS_DAT_PAGE_SIZE"]
    profiles = data["profiles"]
    spec = profiles[profile]
    if "inherit" in spec:
        parent = profiles[spec["inherit"]]
        require("inherit" not in parent, "placement profiles may share one complete base")
        spec = parent | spec
        for field in ("objects", "roots"):
            spec[field] = parent.get(field, []) + spec.get("extra_" + field, [])
    system_inputs = []
    if system is not None:
        require(profile == "production", "driver selection requires the production profile")
        spec, system_inputs = production_driver_objects(data, spec, system)
    if ioc_phase:
        require(profile == "production" and system == "production",
                "IOC timing instrumentation requires the production driver selection")
        phase = data["ioc_phase"]
        owners = set(phase["objects"])
        require(owners <= set(spec["objects"]), "IOC timing instrumentation lacks its objects")
        for field in ("code_data", "writers", "driver_callbacks"):
            spec[field] = {site: row for site, row in spec[field].items()
                           if site.partition(":")[0] not in owners} | phase.get(field, {})
    zones = {}
    for name, zone in (data["zones"] | spec.get("zones", {})).items():
        low, high = [word(v, constants) for v in zone["range"]]
        slots = list(range((low & 65535) // page, ((high - 1) & 65535) // page + 1))
        pages = [word(v, constants) for v in zone["pages"]]
        require(low < high <= 0x100000 and low >> 16 == (high - 1) >> 16,
                f"{name}: invalid window bounds")
        require(len(slots) == len(pages) and all(
            constants["KOS_DAT_SRAM_FIRST"] <= p <= constants["KOS_DAT_PAGE_MASK"]
            for p in pages) and len(pages) == len(set(pages)),
            f"{name}: invalid physical backing")
        zones[name] = dict(zone, range=[low, high], slots=slots, pages=pages)
    require(zones["nucleus"]["slots"] == [1, 2] and zones["nucleus"]["pages"] ==
            [constants["KOS_NUCLEUS_FIRST_PAGE"], constants["KOS_NUCLEUS_FIRST_PAGE"] + 1],
            "nucleus requires actual system slots 1-2 and platform nucleus backing")
    require(zones["common"]["slots"] == [7] and zones["common"]["pages"] ==
            [constants["KOS_COMMON_PAGE"]], "common requires platform backing in slots 7/15")
    sections = {}
    bases = spec.get("section_bases", {})
    for name, zone, role, base in data["sections"] + spec.get("sections", []):
        require(name not in sections, f"duplicate section declaration: {name}")
        base = bases.get(name, base)
        address = None if base is None else word(base, constants)
        require(role in ("code", "data", "const") and zone in zones,
                f"{name}: unknown area role or placement class")
        if role == "code":
            banks = zones[zone].get("banks", [])
            require(banks and len(banks) == len(set(banks)) and
                    set(banks) <= {"system", "working"},
                    f"{name}: {zone} must declare its permitted execution banks")
        if address is not None:
            low, high = zones[zone]["range"]
            require(low <= address < high, f"{name}: base outside {zone} window")
        sections[name] = {"zone": zone, "role": role, "base": address}
    objects, paths = {}, set()
    for name in spec["objects"]:
        require(name not in objects, f"duplicate placement declaration: {name}")
        row = dict(data["objects"][name])
        if name in spec.get("driver_objects", []):
            row["driver"] = True
        source = row["source"]
        require(source not in paths and (ROOT / source).is_file(),
                f"{name}: duplicate or missing source {source}")
        paths.add(source)
        assigned = row["sections"]
        require(assigned and len(assigned) == len(set(assigned)) and
                set(assigned) <= sections.keys(), f"{name}: invalid section ownership")
        require(row["place"] in zones and
                any(sections[a]["zone"] == row["place"] for a in assigned),
                f"{name}: missing primary placement class")
        for role, area in row.get("compile", {}).items():
            require(area in assigned and sections[area]["role"] == role,
                    f"{name}: compiler {role} section {area} is undeclared")
        if source.endswith(".c"):
            code = [a for a in assigned if sections[a]["role"] == "code" and
                    sections[a]["zone"] == row["place"]]
            require(code and "code" not in row.get("compile", {}),
                    f"{name}: compiler CODE must be derived from the primary placement class")
            row["compile"] = {"code": code[0], **row.get("compile", {})}
        for dependency in row.get("data", []):
            require(dependency in zones, f"{name}: unknown DATA dependency {dependency}")
        objects[name] = row
    contexts = resolve_contexts(spec, zones, constants)
    rom = spec.get("rom_load", {})
    used_rom = {}
    first_store = constants["KOS_ROMFS_FIRST_PAGE"]
    after_store = first_store + constants["KOS_ROMFS_PAGE_COUNT"]
    for zone, pages in rom.items():
        require(zone in zones and len(pages) == len(zones[zone]["pages"]) and
                len(set(pages)) == len(pages) and
                all(0 <= n < constants["KOS_ROM_IMAGE_SIZE"] // page and
                    not first_store <= n < after_store for n in pages),
                f"{zone}: invalid, duplicate or recovery-overlapping ROM backing")
        for source, target in zip(pages, zones[zone]["pages"]):
            require(used_rom.setdefault(source, target) == target,
                    f"{zone}: ROM page {source:#x} has inconsistent SRAM backing")
    packed = spec.get("packed", {})
    placed = set()
    for anchor, followers in packed.items():
        require(anchor in sections and sections[anchor]["base"] is not None and anchor not in placed,
                f"{anchor}: invalid packed-area anchor")
        placed.add(anchor)
        for area, align in followers:
            require(area in sections and area not in placed and area not in packed and
                    align > 0 and not align & (align - 1), f"{area}: invalid packed-area placement")
            owner = zones[sections[anchor]["zone"]]
            follower = zones[sections[area]["zone"]]
            owner_pages = dict(zip(owner["slots"], owner["pages"], strict=True))
            require(owner["range"][0] <= follower["range"][0] and
                    follower["range"][1] <= owner["range"][1] and
                    all(owner_pages.get(slot) == page for slot, page in
                        zip(follower["slots"], follower["pages"], strict=True)),
                    f"{area}: packed area does not share the anchor window and backing")
            placed.add(area)
    for name, zone in zones.items():
        if "contexts" in zone:
            context_names(contexts, zone["contexts"], name)
    roots = spec.get("roots", [])
    require(len({row["symbol"] for row in roots}) == len(roots), "duplicate root declaration")
    for row in roots:
        root_contexts(contexts, row)
    resources = (MEMORY, HARDWARE, MEMORY.with_name("irq.inc"), VIEW_LAYOUT, VIEW_CORE,
                 Path(__file__), Path(exeplace.__file__),
                 Path(ihx.__file__), Path(mapcheck.__file__))
    if system_inputs:
        resources += (*system_inputs, Path(systemgen.__file__), Path(systemgen.modpack.__file__),
                      Path(systemgen.modpack.pack_image.__file__))
    inputs = {str(p.resolve().relative_to(ROOT)): sha(p) for p in resources}
    inputs[str(config.relative_to(ROOT)) if config.is_relative_to(ROOT) else config.name] = sha(config)
    plan = {"format": "kos-kernel-plan/1", "profile": profile, "page": page,
            "constants": constants, "objects": objects, "order": spec["objects"],
            "zones": zones, "sections": sections, "packed": packed, "contexts": contexts,
            "gates": spec.get("gates", []), "roots": roots,
            "writers": spec.get("writers", {}), "data_sites": spec.get("data_sites", {}),
            "code_data": spec.get("code_data", {}),
            "driver_callbacks": spec.get("driver_callbacks", {}),
            "boot_seed": spec.get("boot_seed"), "indirect": spec.get("indirect", {}),
            "bootstrap": spec.get("bootstrap"), "pending_graph": spec.get("pending_graph", {}),
            "rom_load": rom,
            "providers": spec.get("providers", {}), "pending": spec.get("pending", []),
            **({key: spec[key] for key in ("driver_owners", "driver_manifests", "driver_order",
                                          "driver_bindings")}
               if system is not None else {}),
            "inputs": inputs, **({"system": system} if system is not None else {}),
            **({"ioc_phase": True} if ioc_phase else {})}
    for site, row in plan["code_data"].items():
        if row.get("generator") == "boot-copies":
            require(row["kind"] == "literal" and site.startswith("start:_SYSTEM_BOOT2:"),
                    f"{site}: invalid generated boot-table declaration")
            row["identity"] = hashlib.sha256(dump([boot_copies(plan), []]).encode()).hexdigest()
    return plan


def resolve_contexts(spec, zones, constants):
    """Resolve seed and remap matrices, checking permanent slots in each state.

    System nucleus identity is required even while the working bank is selected.
    The common page is shared. Working slots 9–10 are owned by the application.
    The declarations are verified against realized writer sites in check_writers.
    """
    contexts = {}
    system, working = spec["seed"]["system"], spec["seed"]["working"]
    seed = [word(p, constants) for p in system + working]
    require(len(system) == len(working) == 8, "boot DAT requires both eight-slot banks")
    require(seed[9:11] != zones["nucleus"]["pages"], "working slots 9-10 need application backing")
    reserved = set(seed[:8]) | {page for name in (spec.get("bootstrap") or {}).get("reserve", ())
                                for page in zones[name]["pages"]}
    preserved = {1: zones["nucleus"]["pages"][0], 2: zones["nucleus"]["pages"][1],
                 7: zones["common"]["pages"][0], 15: zones["common"]["pages"][0]}
    for name, row in spec["contexts"].items():
        bank = row["bank"]
        require(bank in ("system", "working"), f"{name}: missing selected bank")
        table = seed.copy()
        for key, value in row.get("map", {}).items():
            slot = int(key)
            require(0 <= slot < 16 and value is not None,
                    f"{name}: absent DAT slot {slot}")
            table[slot] = word(value, constants)
        for slot, backing in preserved.items():
            require(table[slot] == backing,
                    f"{name}: protected DAT slot {slot} missing or replaced")
        require(table[9:11] == seed[9:11], f"{name}: working application slots 9-10 replaced")
        require(all(0 <= p <= constants["KOS_DAT_PAGE_MASK"] for p in table),
                f"{name}: invalid physical page")
        child = row.get("child_page_zero", False)
        if child:
            require(bank == "working" and constants["KOS_DAT_SRAM_FIRST"] <= table[8] and
                    table[8] not in reserved, f"{name}: child page zero must have distinct working backing")
        contexts[name] = {"name": name, "bank": bank, "pages": table}
        if child:
            contexts[name]["child_page_zero"] = True
    require(contexts and {r["bank"] for r in contexts.values()} == {"system", "working"},
            "declare both system and working contexts")
    return contexts


def make_plan(plan, prefix):
    """Emit compile/link inputs for Make from one resolved plan."""
    names = plan["order"]
    drivers = [name for name in names if plan["objects"][name].get("driver")]
    lines = [prefix + "_OBJECTS := " + " ".join(names),
             prefix + "_DRIVER_OBJECTS := " + " ".join(drivers)]
    for name in names:
        row = plan["objects"][name]
        flags = " ".join("--" + kind + "seg " + area[1:]
                         for kind, area in row.get("compile", {}).items())
        defines = row.get("defines", ())
        require(all(re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*=[0-9]+", flag) for flag in defines),
                f"{name}: invalid compiler define")
        flags = " ".join([flags, *("-D" + flag for flag in defines)]).strip()
        lines.extend((f"{prefix}_SRC_{name} := {row['source']}",
                      f"{prefix}_FLAGS_{name} := {flags}"))
    return "\n".join(lines) + "\n"


@dataclass(frozen=True)
class Contribution:
    """A specific object's area extent, with its declared backer and byte role."""

    name: str
    start: int
    size: int
    zone: str
    role: str
    absolute: bool

    def address(self, offset):
        """Resolve a relocation offset; absolute assembler offsets already use ORG."""
        return offset if self.absolute else self.start + offset

    def contains(self, address):
        """Return whether address names a byte owned by this contribution."""
        return self.start <= address < self.start + self.size


def read_objects(plan, paths):
    """Require exactly the planned inputs and parse their original XL4 records."""
    names = [path.stem for path in paths]
    require(names == plan["order"], "missing, duplicate or out-of-order objects: "
            f"missing={sorted(set(plan['order']) - set(names))}, "
            f"extra={sorted(set(names) - set(plan['order']))}, duplicate="
            f"{sorted(n for n, count in Counter(names).items() if count > 1)}")
    modules = {}
    for name, path in zip(names, paths):
        text = path.read_text(encoding="latin1")
        require(text.splitlines()[0] == "XL4", f"{name}: expected an XL4 object")
        modules[name] = exeplace.Module(name, str(path), text)
    return modules


def section_name(name, flags, assigned):
    """Resolve an assembler-generated numbered ORG area to its declared parent."""
    if name in assigned or not flags & ABS:
        return name
    parent = re.sub(r"\d+$", "", name)
    return parent if parent in assigned else name


def declared_area(plan, name, area, flags, size):
    """Check the area's object ownership regardless of whether it has emitted bytes."""
    assigned = plan["objects"][name]["sections"]
    section = section_name(area, flags, assigned)
    if not size:
        return section
    require(section in assigned, f"{name}: nonempty area {area} missing placement declaration")
    require(flags in (0, ABS), f"{name}:{area}: unsupported linker area flags {flags:#x}")
    return section


def inspect_objects(plan, modules):
    """Check all ownership and collect named definitions before invoking the linker."""
    definitions = {}
    for name, module in modules.items():
        for area, size, flags in module.areas:
            declared_area(plan, name, area, flags, size)
        for symbol, defined, index, value in module.symbols:
            if defined and symbol != ".__.ABS.":
                require(symbol not in definitions,
                        f"ambiguous symbol {symbol}: {definitions.get(symbol, ('',))[0]} and {name}")
                definitions[symbol] = (name, index, value)
    return definitions


def check_unresolved(plan, modules, definitions):
    """Reject unresolved symbol operands and require all declared providers."""
    for name, module in modules.items():
        for reloc in module.relocations:
            if reloc["mode"] & exeplace.R_SYM:
                symbol = module.symbols[reloc["index"]][0]
                if symbol.startswith(("s__", "l__")) and symbol[2:] in plan["sections"]:
                    continue
                require(symbol in definitions, f"{name}: unresolved target {symbol}")
    for name, row in plan["providers"].items():
        if "driver_zone" in row:
            continue  # These bindings use checked linked contributions, not named symbols.
        for role in provider_kinds(row):
            require(row[role] in definitions, f"{name}: unresolved provider {row[role]}")


def link_flags(plan, modules):
    """Build sdld area-base arguments in input order and reject undeclared homes."""
    ordered = list(dict.fromkeys(area for module in modules.values()
                                for area, size, flags in module.areas
                                if not flags & ABS and (size or area in plan["sections"])))
    result = []
    bases = section_bases(plan, modules)
    for area in ordered:
        base = bases[area]
        require(base is not None, f"{area}: relative area without a link base")
        result.extend(("-b", f"{area}={base:#x}"))
    return result


def section_bases(plan, modules):
    """Lay out declared packed areas from true REL sizes and alignment.

    The fixed anchor establishes the first address. Each owned contribution
    follows its predecessor; alignment holes and unmatched bases remain
    subject to the same linked allocation bounds as any explicit section.
    """
    sizes = Counter()
    for module in modules.values():
        for name, size, flags in module.areas:
            if not flags & ABS:
                sizes[name] += size
    bases = {name: section["base"] for name, section in plan["sections"].items()}
    for anchor, followers in plan.get("packed", {}).items():
        cursor = bases[anchor] + sizes[anchor]
        for name, align in followers:
            cursor = (cursor + align - 1) & -align
            bases[name] = cursor
            cursor += sizes[name]
    return bases


def validate_plan(plan, config, *, system=None, ioc_phase=False):
    """Re-derive all plan fields using the caller's authoritative configuration.

    A serialized plan supplies neither an alternate source of policy nor a
    replacement for live input identity. Compare normalized serialization so
    numeric and boolean types remain distinct.
    """
    resolved = load_plan(config, plan["profile"], system=system, ioc_phase=ioc_phase)
    require(dump(plan) == dump(resolved),
            "stale or edited placement plan: differs from the authoritative declaration or inputs")
    return resolved


def link(plan, paths, output, linker, *, config=CONFIG, system=None, ioc_phase=False):
    """Validate the serialized plan before starting a linker or writing output."""
    return _link_resolved(validate_plan(plan, config, system=system, ioc_phase=ioc_phase),
                          paths, output, linker)


def _link_resolved(plan, paths, output, linker):
    """Link the checked original object list and refuse unfinished production roots."""
    modules = read_objects(plan, paths)
    definitions = inspect_objects(plan, modules)
    if plan["pending"]:
        # A partial native graph never certifies the normal image.
        raise PlacementError(f"{plan['profile']} placement incomplete after inspecting "
                             f"{len(modules)} compiled objects: " + "; ".join(plan["pending"]))
    check_unresolved(plan, modules, definitions)
    output_dir = output.resolve().parent
    tool = str(Path(linker).resolve()) if "/" in linker else linker
    filenames = [os.path.relpath(p.resolve(), output_dir) for p in paths]
    return subprocess.run([tool, "-n", "-m", "-w", "-i", output.name,
                           *link_flags(plan, modules), *filenames], cwd=output_dir, check=True)


def contributions(plan, modules, area_map):
    """Derive exact object intervals from linker order and validate each allocation.

    sdld packs REL,CON contributions in the object order; ABS areas retain their
    ORG. Check reported area sizes against their sum and reject occupied overlap.
    """
    offset = defaultdict(int)
    result = {}
    occupied = []
    bases = section_bases(plan, modules)
    for name, module in modules.items():
        origins = dict((area, int(address, 16)) for area, address in AREA_LINE.findall(module.text))
        for index, (area, size, flags) in enumerate(module.areas):
            if not size:
                continue
            section = declared_area(plan, name, area, flags, size)
            row = plan["sections"][section]
            zone = plan["zones"][row["zone"]]
            require(area in area_map, f"{name}:{area}: absent linked area")
            base, linked_size = area_map[area]
            absolute = bool(flags & ABS)
            start = origins[area] if absolute else base + offset[area]
            offset[area] += size
            require(absolute == (bases[section] is None) and
                    (absolute or base == bases[section]) and
                    zone["range"][0] <= start < start + size <= zone["range"][1],
                    f"{name}:{area} [{start:#x},{start+size:#x}) outside {row['zone']} window")
            require(offset[area] <= linked_size, f"{name}:{area}: inconsistent linked area extent")
            extent = Contribution(area, start, size, row["zone"], row["role"], absolute)
            result[name, index] = extent
            occupied.append((start, start + size, name, area))
    for area, used in offset.items():
        require(used == area_map[area][1], f"{area}: unowned linked bytes")
    require(not set(name for name, (_, size) in area_map.items() if size) - offset.keys(),
            "link contains undeclared areas")
    ordered = sorted(occupied)
    for left, right in zip(ordered, ordered[1:]):
        require(left[1] <= right[0], f"linked areas overlap: {left[2:]} and {right[2:]}")
    return result


def symbol_bindings(definitions, extents, symbols):
    """Bind global definitions to actual linked addresses and their owning areas."""
    for symbol, (name, index, local) in definitions.items():
        extent = extents.get((name, index))
        if extent is None:
            require(symbols.get(symbol) == local, f"{name}: unowned linked symbol {symbol}")
        else:
            require(symbols.get(symbol) == extent.address(local) and
                    extent.start <= symbols[symbol] <= extent.start + extent.size,
                    f"{name}: {symbol} has an out-of-window or unexpected linked address")


def operand_owner(name, module, reloc, definitions, extents, symbols):
    """Resolve a symbol or internal-area relocation, including its addend."""
    index, mode, addend = reloc["index"], reloc["mode"], reloc["addend"]
    if mode & exeplace.R_SYM:
        bits = 8 * reloc["raw_bytes"]
        addend -= (1 << bits) if addend >= 1 << (bits - 1) else 0
        symbol = module.symbols[index][0]
        if symbol not in definitions:
            return symbol, None, symbols[symbol] + addend
        owner, area, _ = definitions[symbol]
        return symbol, extents.get((owner, area)), symbols[symbol] + addend
    target = extents.get((name, index))
    symbol = module.areas[index][0]
    if target is None:
        require(module.areas[index][1] == 0 and "s_" + symbol in symbols,
                f"{name}: unresolved internal area {symbol}")
        return symbol, None, symbols["s_" + symbol] + addend
    return symbol, target, target.address(addend)


def instruction_rows(module, listing, extents):
    """Classify complete toolchain listings, including expanded macros.

    Every emitted byte must be covered exactly once by a listed instruction or
    data directive. An omitted line cannot turn a branch into a code pointer
    or hide a DAT write. Instructions require an executable declared section.
    """
    areas = {row[0]: i for i, row in enumerate(module.areas)}
    active = areas.get("_CODE")
    parent, org = "_CODE", 0
    output, directives, lengths, covered = {}, {}, {}, set()
    high = {(r["source_area"], r["offset"]): (r["addend"] >> 8) & 255
            for r in module.relocations if r["mode"] & 0x81 == 0x81}
    continuation = None
    for line in listing.read_text(errors="replace").splitlines():
        sec = re.search(r"\s\d+\s+\.area\s+(\w+)", line, re.I)
        origin = re.search(r"\s\d+\s+\.org\s+", line, re.I)
        if sec or origin:
            if sec:
                parent = sec[1]
                active = areas.get(parent)
            else:
                active = areas.get(f"{parent}{org}")
                org += 1
            continuation = None
            continue
        extent = extents.get((module.name, active))
        if extent is None:
            continue
        insn, data = LIST_INSN.match(line), LIST_DATA.match(line)
        more = LIST_MORE.match(line) if continuation is not None else None
        if insn or data:
            row = insn or data
            offset, listed = int(row[1], 16), row[2]
            origin = offset
            if insn:
                require(extent.role == "code",
                        f"{module.name}:{extent.name}+{offset:#x}: instruction in non-executable area")
                output[active, offset] = insn[3].lower()
        elif more:
            origin, offset = continuation
            listed = more[1]
        else:
            continuation = None
            continue
        raw = [int(byte, 16) for byte in re.findall(r"[0-9A-F]{2}", listed)]
        for delta, byte in enumerate(raw):
            at = offset + delta
            expected = high.get((active, at), module.images[active].get(at))
            require((active, at) not in covered and expected == byte,
                    f"{module.name}:{extent.name}+{at:#x}: listing/object content differs")
            covered.add((active, at))
        if insn:
            lengths[active, offset] = len(raw)
        if (data or more) and extent.role == "code":
            directives[active, origin] = offset + len(raw) - origin
        continuation = (origin, offset + len(raw)) if data or more else None
    for area, values in module.images.items():
        extent = extents.get((module.name, area))
        missing = [offset for offset in values if (area, offset) not in covered]
        require(not missing, f"{module.name}:{extent.name if extent else area}: unclassified emitted bytes "
                f"at {', '.join(hex(k) for k in missing[:6])}")
    return output, directives, lengths


def code_data_identity(module, area, offset, size):
    """Bind one emitted directive to its exact bytes and relocation targets."""
    raw = [module.images[area][at] for at in range(offset, offset + size)]
    fields = []
    for reloc in module.relocations:
        at = reloc["offset"]
        if reloc["source_area"] == area and offset <= at < offset + size:
            index, mode = reloc["index"], reloc["mode"]
            target = (module.symbols if mode & exeplace.R_SYM else module.areas)[index][0]
            fields.append([at - offset, mode, reloc["addend"], target])
    return hashlib.sha256(dump([raw, fields]).encode()).hexdigest()


def classify_code_data(plan, module, extents, listing):
    """Account for declared data in executable sections and recover encoded branches.

    A directive identity covers its original bytes and exact named relocations.
    An encoded transfer owns a separate adjacent operand directive. Submit that
    operand to the same linked target, gate and DATA checks as named instructions.
    """
    instructions, directives, lengths = listing
    result = []
    operands = set()
    switches = {}
    relocs = {(r["source_area"], r["offset"]): r for r in module.relocations}
    for (area, offset), size in sorted(directives.items()):
        extent = extents[module.name, area]
        site = f"{module.name}:{extent.name}:{offset:#x}"
        declared = plan["code_data"].get(site)
        require(declared is not None, f"{site}: undeclared data directive in executable area")
        observed = code_data_identity(module, area, offset, size)
        require_observed_identity(module, area, offset, size, observed, declared["identity"],
                                  f"{site}: changed executable-area directive")
        kind = declared["kind"]
        opcode = module.images[area][offset]
        if kind in ("call", "jump"):
            operand = offset + 1
            rel = relocs.get((area, operand))
            ops = exeplace.CALL_OPS if kind == "call" else exeplace.JUMP_OPS
            require(opcode in ops and size == 1 and directives.get((area, operand)) == 2 and
                    rel and not rel["mode"] & (exeplace.R_BYTE | exeplace.R_PCR),
                    f"{site}: encoded {kind} needs a separate relocated word operand")
            require(declared.get("target"), f"{site}: encoded {kind} needs a target symbol")
            instructions[area, offset] = "call" if kind == "call" else "jp"
            lengths[area, offset] = 3
            operands.add((area, operand))
        elif kind == "jump-table":
            rel = relocs.get((area, offset))
            require(size == 2 and rel and rel["mode"] == 0 and rel["index"] == area,
                    f"{site}: switch cell must be a word relocated within its contribution")
            key = (area, declared["dispatch"], declared.get("selector", "high"))
            switches.setdefault(key, []).append(offset)
        elif kind != "literal":
            require(kind == "operand" and (area, offset) in operands,
                    f"{site}: unowned encoded branch operand or unknown data role")
        require((kind == "operand") == ((area, offset) in operands),
                f"{site}: encoded branch operand needs an explicit operand declaration")
        result.append(dict(declared, site=site, address=extent.address(offset), size=size))
    for (area, dispatch, selector), cells in switches.items():
        guard = check_switch_index(module, area, dispatch, cells, relocs, lengths, selector)
        for row in result:
            if row["kind"] == "jump-table" and row["dispatch"] == dispatch:
                row["guard"] = guard
    check_literal_fallthrough(module, extents, lengths, result)
    return result


def check_switch_index(module, area, dispatch, cells, relocs, lengths, selector):
    """Check the compiler's bounded switch idiom and exact table base."""
    count = len(cells)
    table = dispatch + 1
    require(0 < count < 256 and cells == list(range(table, table + count * 2, 2)),
            f"{module.name}: switch cells must follow their dispatch contiguously")
    if selector == "low":
        return check_low_switch(module, area, dispatch, count, relocs, lengths)
    require(selector == "high", f"{module.name}: unsupported switch selector")
    # Reject SEL < 256-count. Adding count wraps the remaining selectors
    # to 0..count-1. BC doubles this index and HL fetches the relocated word.
    prefix = (0x4F, 0xD6, 256 - count, 0xDA, None, None, 0x79, 0xC6, count,
              0x4F, 0xD5, 0xFD, 0xE1, 0x06, 0, 0x21, None, None,
              0x09, 0x09, 0x4E, 0x23, 0x66, 0x69, 0xE9)
    first = dispatch + 1 - len(prefix)
    data = module.images[area]
    require((area, first) in lengths and lengths.get((area, dispatch)) == 1 and
            all(data.get(first + index) == value for index, value in enumerate(prefix)
                if value is not None), f"{module.name}: unbounded or changed switch dispatch")
    fallback = relocs.get((area, dispatch - 20))
    base = relocs.get((area, dispatch - 8))
    require(fallback and fallback["mode"] == 0 and fallback["index"] == area and
            fallback["addend"] >= table + count * 2 and base and base["mode"] == 0 and
            base["index"] == area and base["addend"] == table,
            f"{module.name}: unbound switch fallback or table base")
    return first


def check_low_switch(module, area, dispatch, count, relocs, lengths):
    """Check a low-byte SDCC switch and return its earliest safe entry.

    The compare uses either C or the same indexed byte subsequently loaded
    into C. A carry goes to the default path past the complete table. Only
    the bounded index can reach the word fetch and register branch.
    """
    data = module.images[area]
    suffix = (0x06, 0, 0x21, None, None, 0x09, 0x09, 0x4E, 0x23, 0x66, 0x69, 0xE9)
    first = dispatch + 1 - len(suffix)
    require(all(data.get(first + i) == value for i, value in enumerate(suffix) if value is not None),
            f"{module.name}: changed low switch word fetch")
    base = relocs.get((area, first + 3))
    require(base and base["mode"] == 0 and base["index"] == area and base["addend"] == dispatch + 1,
            f"{module.name}: unbound low switch table base")
    pair = tuple(data.get(first + delta) for delta in (-3, -2, -1))
    load = 3 if pair[0] in (0xDD, 0xFD) and pair[1] == 0x4E else 0
    end = first - load
    relative = data.get(end - 2) == 0x38 and lengths.get((area, end - 2)) == 2
    branch = end - (2 if relative else 3)
    if relative:
        offset = data[branch + 1]
        fallback = end + offset - (256 if offset >= 128 else 0)
    else:
        rel = relocs.get((area, branch + 1))
        require(data.get(branch) == 0xDA and rel and rel["mode"] == 0 and rel["index"] == area,
                f"{module.name}: unbound low switch fallback")
        fallback = rel["addend"]
    require(fallback >= dispatch + 1 + count * 2 and (area, fallback) in lengths,
            f"{module.name}: low switch fallback enters the table")
    compare = (pair[0], 0x96, pair[2]) if load else (0x91,)
    guard = branch - len(compare) - 2
    expected = (0x3E, count - 1, *compare)
    require((area, guard) in lengths and all(data.get(guard + i) == value
                                            for i, value in enumerate(expected)),
            f"{module.name}: unbounded or changed low switch comparison")
    return guard


def code_data_ranges(rows):
    """Describe literal bytes, selector cells and guarded instruction entries."""
    non_code = {address: row["site"] for row in rows if row["kind"] in ("literal", "jump-table")
                for address in range(row["address"], row["address"] + row["size"])}
    switches = {row["address"] for row in rows if row["kind"] == "jump-table"}
    guarded = {}
    for row in rows:
        if row["kind"] == "jump-table":
            offset = int(row["site"].rsplit(":", 1)[1], 0)
            dispatch = row["address"] - offset + row["dispatch"]
            # Only the first instruction, which saves the selector, may be entered.
            guard = dispatch - row["dispatch"] + row["guard"]
            for address in range(guard + 1, dispatch + 1):
                guarded[address] = row["site"]
    return non_code, switches, guarded


def check_switch_target(source, target, address, starts, non_code, label):
    require(source == target and address not in non_code and starts.get(address) == target,
            f"{label}: switch cell lacks an instruction target in its own contribution")


def terminates_fallthrough(data, offset, length):
    """Recognize unconditional transfers at an actual instruction boundary."""
    opcode = data[offset]
    if opcode in (0xC9, 0xE9):
        return length == 1
    if opcode == 0xC3:
        return length == 3
    if opcode == 0x18:
        return length == 2
    if length == 2 and opcode in (0xDD, 0xFD):
        return data[offset + 1] == 0xE9
    return length == 2 and opcode == 0xED and data[offset + 1] in range(0x45, 0x80, 8)


def check_literal_fallthrough(module, extents, lengths, rows):
    """Require each literal run to start just after an unconditional transfer."""
    stopped = set()
    for (area, offset), length in lengths.items():
        if terminates_fallthrough(module.images[area], offset, length):
            stopped.add(extents[module.name, area].address(offset) + length)
    for row in rows:
        if row["kind"] in ("literal", "jump-table"):
            require(row["address"] in stopped,
                    f"{row['site']}: executable fallthrough into literal; "
                    "precede the literal run with an unconditional transfer")
            stopped.add(row["address"] + row["size"])


def direct_kind(module, area, offset, mode, insns):
    """Classify only actual CALL/JP and relative direct branches by operand site."""
    if mode & exeplace.R_PCR:
        return "relative" if insns.get((area, offset - 1)) in ("jr", "djnz") else None
    if mode & exeplace.R_BYTE:
        return None
    opcode = module.images[area].get(offset - 1)
    mnemonic = insns.get((area, offset - 1))
    if mnemonic == "call" and opcode in exeplace.CALL_OPS:
        return "call"
    if mnemonic == "jp" and opcode in exeplace.JUMP_OPS:
        return "jump"
    return None


def operand_width(mode):
    """Return the emitted operand width of an XL4 relocation."""
    return 1 if mode & (exeplace.R_BYTE | exeplace.R_PCR) else 2


def exact_target(image, source, reloc, expected, label):
    """Check actual linked operand bits for direct, pointer and DATA references."""
    at = source.address(reloc["offset"])
    mode = reloc["mode"]
    if mode & exeplace.R_PCR:
        expected = (expected - at - 1) & 255
    elif mode & exeplace.R_BYTE:
        # For this XL4 target, bit 7 selects the high byte of an address.
        expected = (expected >> (8 if mode & 0x80 else 0)) & 255
    else:
        expected &= 65535
    width = operand_width(mode)
    actual = sum(image.get(at + i, -65536) << (8 * i) for i in range(width))
    require(actual == expected, f"{label}: linked relocation at {at:#x}: "
            f"expected {expected:#x}, found {actual:#x}")


def visible(plan, zone, context):
    """Check that the selected bank reaches every page of the placement class."""
    row = plan["zones"][zone]
    bank = 8 if context["bank"] == "working" else 0
    return all(context["pages"][bank + slot] == page
               for slot, page in zip(row["slots"], row["pages"]))


def executable(plan, zone, context):
    """Require both the declared execution bank and mapped backing of CODE."""
    row = plan["zones"][zone]
    contexts = row.get("contexts", "all")
    return (context["bank"] in row["banks"] and
            (contexts == "all" or context["name"] in contexts) and visible(plan, zone, context))


def context_names(contexts, selection, subject):
    """Resolve an explicit nonempty context set or the full declared matrix."""
    if selection == "all":
        return tuple(contexts)
    require(isinstance(selection, list) and selection and len(selection) == len(set(selection)) and
            set(selection) <= contexts.keys(), f"{subject}: declare valid execution contexts")
    return tuple(selection)


def root_contexts(contexts, root):
    """Require asynchronous/vector roots to cover every declared runtime context."""
    name = root["symbol"]
    require(not ("context" in root and "contexts" in root), f"{name}: ambiguous root contexts")
    names = context_names(contexts, root.get("contexts", [root.get("context")]), name)
    if root.get("kind") in ("irq", "nmi", "rst"):
        require(set(names) == contexts.keys(), f"{name}: asynchronous root omits execution contexts")
    return names


def native_identity(module, area, *, end=None):
    """Return the digest of emitted area offsets/bytes before relocations.

    Hash exact relocation indexes and addends too so a changed branch operand
    invalidates the reviewed gate or mapping-writer contract. When end is
    provided the caller independently checks the following generated table.
    """
    code = sorted((at, value) for at, value in module.images.get(area, {}).items()
                  if end is None or at < end)
    fields = [r for r in module.relocations if r["source_area"] == area and
              (end is None or r["offset"] < end)]
    targets = [module.symbols[r["index"]][0] if r["mode"] & exeplace.R_SYM
               else module.areas[r["index"]][0] for r in fields]
    return hashlib.sha256(dump([code, fields, targets]).encode()).hexdigest()


def require_observed_identity(module, area, offset, size, observed, declared, label):
    """Refuse an identity mismatch with the observed site bytes and digest."""
    if observed != declared:
        data = module.images[area]
        sample = " ".join(f"{data[at]:02x}" for at in range(offset, offset + size) if at in data)
        raise PlacementError(f"{label} at {offset:#x}: observed bytes {sample}, identity {observed}")


def nearest_symbol(definitions, name, area, offset):
    """Name the containing exported entry when available, then its exact offset."""
    roots = [(value, symbol) for symbol, (owner, index, value) in definitions.items()
             if owner == name and index == area and value <= offset]
    value, symbol = max(roots, default=(0, name))
    return f"{symbol}+{offset-value:#x}"


def gate_at(plan, name, source, site, symbol, transitions):
    """Find a scoped gate's exact operand; update the consumed-contract set."""
    matches = [row for row in plan["gates"] if row["object"] == name and
               row["area"] == source.name and row["site"] == site and row["target"] == symbol]
    require(len(matches) <= 1, f"ambiguous gate at {name}:{source.name}+{site:#x}")
    if matches:
        transitions.add((name, source.name, site))
        return matches[0]
    return None


def check_gate(plan, module, area, gate, source, target, site, image, label):
    """Validate a reviewed transition at a concrete relocation, with link-derived targets.

    Entry and transfer states are distinct. A working caller's gate must execute
    from common before it can select system. A scoped body hash conserves the
    reviewed setup/teardown, stack, DATA and clobber contract.
    """
    before, transfer, after = (plan["contexts"][gate[key]] for key in
                               ("entry", "transfer", "return"))
    require(gate.get("contract") and gate.get("stack") and gate.get("clobbers"),
            f"{label}: incomplete gate contract")
    require_observed_identity(module, area, site - 1, 3, native_identity(module, area),
                              gate["identity"], f"{label}: stale gate contract")
    if before["bank"] == "working" and target.zone == "nucleus":
        select = gate.get("select", -1)
        port = plan["constants"]["KOS_DAT_CONTROL_PORT"]
        register = plan["constants"]["KOS_DAT_CONTROL"]
        control = plan["constants"]["KOS_DAT_CTL_SYSTEM"]
        prefix = [0x3E, control, 0x32, register & 255, register >> 8,
                  0x01, port & 255, port >> 8, 0xED, 0x79]
        require(source.zone == "common" and 8 <= select < site and
                [image.get(source.address(select) - 8 + n) for n in range(10)] == prefix,
                f"{label}: no verified common select-system before nucleus transfer")
    if gate.get("provider"):
        provider = plan["providers"][gate["provider"]]
        require(provider["code"] == gate["target"] and
                ("data" not in provider or provider["data_place"] in gate.get("data", [])),
                f"{label}: gate does not bind the exact CODE/DATA provider")
    require(executable(plan, source.zone, before) and executable(plan, source.zone, transfer) and
            executable(plan, source.zone, after) and executable(plan, target.zone, transfer) and
            all(visible(plan, data, transfer) for data in gate.get("data", [])),
            f"{label}: gate does not select required bank, CODE or DATA backing")


def check_emitted(modules, extents, image):
    """Bind executable, initialized and constant bytes to the original objects.

    Relocated operand bytes are validated separately after symbol resolution.
    The remaining byte comparison includes actual OUT/branch instructions and
    rejects linked bytes with no object owner.
    """
    owned = set()
    for name, module in modules.items():
        relocated = set()
        for row in module.relocations:
            area, at = row["source_area"], row["offset"]
            relocated.add((area, at))
            if not row["mode"] & (exeplace.R_BYTE | exeplace.R_PCR):
                relocated.add((area, at + 1))
        for area, values in module.images.items():
            extent = extents.get((name, area))
            require(extent is not None or not values, f"{name}: bytes without a linked contribution")
            for offset, value in values.items():
                address = extent.address(offset)
                require(extent.contains(address), f"{name}: emitted bytes outside {extent.name}")
                owned.add(address)
                if (area, offset) not in relocated:
                    require(image.get(address) == value,
                            f"{name}:{extent.name}+{offset:#x}: linked instruction/data byte differs")
    require(owned == image.keys(), "linked image has missing or unowned emitted bytes")


def check_data_operand(plan, module, area, source, target, site, symbol, address, source_maps):
    """Check exact bounds and required DATA backing for a loaded operand."""
    label = f"{module.name}:{source.name}+{site:#x} -> {symbol}"
    if source.role == "code" and target.role != "code":
        require(target.start <= address <= target.start + target.size,
                f"{label}: pointer operand escapes its DATA contribution at {address:#x}")
    stable = target.zone == source.zone or (source_maps and
             all(visible(plan, target.zone, context) for context in source_maps))
    data_site = f"{module.name}:{source.name}:{site:#x}"
    access = plan["data_sites"].get(data_site)
    if access:
        require_observed_identity(module, area, site, 2, native_identity(module, area),
                                  access["identity"], f"{label}: stale DATA transition")
        require(access["target"] == symbol and access["contract"] and
                visible(plan, target.zone, plan["contexts"][access["context"]]),
                f"{label}: invalid linked DATA transition")
    require(stable or access or target.zone in plan["objects"][module.name].get("data", []),
            f"{label}: DATA backing is not guaranteed by caller/binding")
    return data_site if access else None


def check_edges(plan, modules, definitions, extents, symbols, image, listings, literals, starts, switches,
                guarded=None, pending=None):
    """Validate linked operands and classify near, gated and indirect graph edges.

    DATA is checked at each use, separately from direct code visibility. A code
    pointer is an indirect obligation, even when its raw word resembles a CALL.
    """
    edges = []
    guarded = {} if guarded is None else guarded
    pending = {} if pending is None else pending
    deferred = {}
    transitions = set()
    data_sites = set()
    contexts = plan["contexts"]
    root_maps = {root["symbol"]: set(root_contexts(contexts, root)) for root in plan["roots"]}
    zone_maps = {zone: tuple(context for context in contexts.values()
                            if executable(plan, zone, context))
                 for zone, row in plan["zones"].items() if "banks" in row}
    for name, module in modules.items():
        row = plan["objects"][name]
        operands = {(r["source_area"], r["offset"]) for r in module.relocations}
        for (area, offset), mnemonic in listings[name].items():
            opcode = module.images[area][offset]
            source = extents[name, area]
            if mnemonic in ("call", "jp") and opcode in exeplace.CALL_OPS | exeplace.JUMP_OPS:
                require((area, offset + 1) in operands,
                        f"{name}:{source.name}+{offset:#x}: direct branch without relocation; use a declared symbol or gate")
            if mnemonic in ("jr", "djnz") and opcode in (0x10, 0x18, 0x20, 0x28, 0x30, 0x38) and (
                    area, offset + 1) not in operands:
                start = source.address(offset)
                displacement = image[start + 1]
                address = (start & ~0xFFFF) | ((start + 2 + displacement -
                                              (256 if displacement >= 128 else 0)) & 0xFFFF)
                low, high = plan["zones"][source.zone]["range"]
                require(low <= address < high, f"{name}:{source.name}+{offset:#x}: "
                        "relative branch leaves its window without a relocation")
                require(address not in literals, f"{name}:{source.name}+{offset:#x}: "
                        f"relative branch targets non-executable literal {literals.get(address, '')}")
                require(address not in guarded, f"{name}:{source.name}+{offset:#x}: bypasses switch guard")
                owner = starts.get(address)
                require(owner is not None and owner.zone == source.zone,
                        f"{name}:{source.name}+{offset:#x}: relative branch target {address:#x} "
                        "is not an instruction start in its declared window")
        for reloc in module.relocations:
            area, site = reloc["source_area"], reloc["offset"]
            source = extents[name, area]
            symbol, target, address = operand_owner(name, module, reloc, definitions, extents, symbols)
            label = f"{name}:{nearest_symbol(definitions, name, area, site)} [{source.zone}] -> {symbol}"
            exact_target(image, source, reloc, address, label)
            key = f"{name}:{source.name}:{site:#x}"
            if source.address(site) in switches:
                require(address not in guarded, f"{label}: switch cell bypasses switch guard")
                check_switch_target(source, target, address, starts, literals, label)
                edges.append({"site": source.address(site), "target": address,
                              "kind": "bounded-switch", "edge": label})
                continue
            if source.address(site) in literals:
                data_bound = (target is not None and target.role != "code" and
                              target.start <= address <= target.start + target.size)
                require(target is not None and (data_bound or address in literals),
                        f"{label}: non-executable literal contains a relocation to executable code "
                        f"or outside its declared data bounds at {address:#x}")
            kind = direct_kind(module, area, site, reloc["mode"], listings[name])
            template = plan["code_data"].get(f"{name}:{source.name}:{site - 1:#x}", {}) if kind else {}
            if template:
                expected = template["target"]
                bound = definitions.get(expected)
                require(bound and target and extents.get(bound[:2]) == target and
                        symbols[expected] == address and
                        (not reloc["mode"] & exeplace.R_SYM or symbol == expected),
                        f"{label}: encoded {kind} target differs from {expected}")
                label += f" ({expected})" if expected != symbol else ""
            if target is None:
                if kind and not reloc["mode"] & exeplace.R_SYM:
                    boundary = starts.get(address)
                    section = plan["sections"][symbol]
                    if section["role"] == "code" and boundary and boundary.zone == section["zone"]:
                        target = boundary
            if target is None:
                require(not kind, f"{label}: direct {kind} lacks executable target ownership")
                continue  # linker-provided bounds and absolute numeric definitions
            if (plan.get("driver_order") and source.role == "code" and target.role != "code" and
                    address in starts and starts[address].role == "code" and
                    address != target.start + target.size):
                raise PlacementError(f"{label}: DATA reference resolves into executable CODE at {address:#x}")
            label += f" [{target.zone}]"
            place = plan["zones"][target.zone]
            require(place["range"][0] <= address <= place["range"][1],
                    f"{label}: relocation outside target window")
            if kind and source.role == "code":
                require(address not in guarded, f"{label}: direct {kind} bypasses switch guard")
                require(address not in literals, f"{label}: direct {kind} targets non-executable literal "
                        f"{literals.get(address, '')}")
                require(target.role == "code" and target.contains(address),
                        f"{label}: branch targets data, padding or out-of-window code")
                require(starts.get(address) == target, f"{label}: direct {kind} target {address:#x} "
                        "is not an instruction start in its linked contribution")
                gate = gate_at(plan, name, source, site, symbol, transitions)
                names = context_names(contexts, template.get("contexts"), label) if template else ()
                source_maps = tuple(contexts[key] for key in names) if template else zone_maps[source.zone]
                if gate:
                    check_gate(plan, module, area, gate, source, target, site, image, label)
                    require(not template or set(names) == {gate["entry"]},
                            f"{label}: gate does not cover encoded entry contexts")
                    kind = "gated-" + kind
                else:
                    near = source_maps and all(executable(plan, target.zone, context)
                                               for context in source_maps)
                    if not near:
                        residual = [kind, symbol, reloc["addend"], target.zone]
                        require(pending.get(key) == residual,
                                f"{label}: cross-window {kind}; use a checked placement gate")
                        deferred[key] = residual
                        kind = "pending-" + kind
                # The copied bytes execute in their declared maps. Their linked
                # source's backing and DATA claims cannot follow the copy.
                if template:
                    if template.get("child_vector") is not None:
                        require(any(contexts[key].get("child_page_zero") for key in names),
                                f"{label}: child vector omits the child working mapping")
                    target_contexts = {gate["transfer"]} if gate else set(names)
                    require(target_contexts <= root_maps.get(template["target"], set()),
                            f"{label}: target root omits template execution contexts")
                # Every direct entry must guarantee the callee's DATA.
                owner = definitions[symbol][0] if reloc["mode"] & exeplace.R_SYM else name
                required = set(plan["objects"][owner].get("data", []))
                if gate:
                    transfer = contexts[gate["transfer"]]
                    guaranteed = {zone for zone in required if visible(plan, zone, transfer)}
                else:
                    guaranteed = {zone for zone in required if source_maps and
                                  all(visible(plan, zone, context) for context in source_maps)}
                    if not template:
                        guaranteed.update(row.get("data", []))
                require(required <= guaranteed, f"{label}: gate/caller lacks DATA {sorted(required - guaranteed)}")
            elif target.role == "code" and address not in literals:
                if target.contains(address):
                    require(address not in guarded, f"{label}: code pointer bypasses switch guard")
                kind = "code-pointer"
            else:
                kind = "data"
                access = check_data_operand(plan, module, area, source, target, site, symbol, address,
                                            zone_maps.get(source.zone, ()))
                if access:
                    data_sites.add(access)
            edges.append({"site": source.address(site), "target": address, "kind": kind, "edge": label,
                          "operand": key, "symbol": symbol, "addend": reloc["addend"],
                          "target_zone": target.zone, "mode": reloc["mode"],
                          "width": operand_width(reloc["mode"])})
    require(transitions == {(r["object"], r["area"], r["site"]) for r in plan["gates"]},
            "unused or missing linked gate operand")
    require(data_sites == plan["data_sites"].keys(), "unused or missing linked DATA transition")
    require(deferred == pending, "declared pending direct crossings differ from the linked graph")
    return edges


def writer_span(rule, image, address, site, symbols):
    """Verify immediate inputs and bounds for the linked boot and IRQ OUT loops.

    Other dynamic writers use the reviewed body and the scope of their input
    provider. A changed body invalidates its recorded identity.
    """
    form = rule.get("form")
    if form == "boot":
        suffix = [0x7E, 0xED, 0x79, 0x23, 0x0C, 0x79, 0xFE, 16, 0x20, 0xF6]
        require([image.get(address - 1 + i) for i in range(len(suffix))] == suffix and
                [image.get(address - 4 + i) for i in range(3)] == [0x01, 0, 0] and
                rule["slots"] == list(range(16)), f"{site}: boot DAT loop bounds differ")
    elif form == "boot-mirrored":
        seed = symbols[rule["seed"]] & 65535
        mirror = symbols["kos_dat_state"]
        expected = [0x21, seed & 255, seed >> 8, 0x11, mirror & 255, mirror >> 8, 0x01, 0, 0,
                    0x7E, 0x12, 0xED, 0x79, 0x23, 0x1C, 0x0C, 0x79, 0xFE, 16, 0x20, 0xF4]
        require([image.get(address - 11 + i) for i in range(len(expected))] == expected and
                rule["slots"] == list(range(16)), f"{site}: boot DAT loop or linked seed differs")
    elif form in ("irq-force", "irq-restore"):
        bc = [0x01, 3, 0] if form == "irq-force" else [0x0E, 3]
        low = address - 6 - len(bc)
        require([image.get(low + i) for i in range(len(bc))] == bc and
                [image.get(address + i) for i in (-3, -2, -1, 0, 1, 2, 3, 4, 5, 6)] ==
                [0x16, 4, 0x7E, 0xED, 0x79, 0x23, 0x0C, 0x15, 0x20, 0xF8] and
                rule["slots"] == [3, 4, 5, 6], f"{site}: IRQ DAT loop bounds differ")
    elif form == "second-code":
        require([image.get(address + i) for i in (-6, -5, -4, 0, 1)] ==
                [0x2C, 0x0C, 0x7E, 0xED, 0x51] and rule["slots"] == [4],
                f"{site}: second CODE DAT port differs")

    elif form == "port-immediate":
        require(image.get(address) == 0xD3 and image.get(address + 1) == rule["port"] >= 16,
                f"{site}: immediate peripheral port can reach DAT")
    elif form == "peripheral-c":
        at = address + rule["operand"]
        require(image.get(at) == 0x0E and image.get(at + 1) == rule["peripheral"] >= 16,
                f"{site}: low peripheral port differs from its verified loop input")
    elif form == "sound-reset-loop":
        require([image.get(address + i) for i in range(-7, -5)] == [0x0E, 0xE0] and
                [image.get(address + i) for i in range(-2, 8)] ==
                [0x06, 4, 0xED, 0xB3, 0x0C, 0x79, 0xFE, 0xE4, 0x20, 0xF3],
                f"{site}: sound reset loop no longer emits ports E0h–E3h")
    elif form == "indexed-sound-port":
        require([image.get(address + i) for i in range(-5, 2)] ==
                [0x7E, 0xC6, rule["peripheral"], 0x4F, 0x23, 0xED, 0xA3],
                f"{site}: checked sound-port selector differs")
    elif form == "diagnostic-port":
        require([image.get(address + i) for i in range(-9, 3)] ==
                [0x7E, 0xFE, 0x10, 0xD8, 0x4F, 0x23, 0x7E, 0x06, 0x00, 0xED, 0x79, 0xC9],
                f"{site}: diagnostic mapper-port refusal sequence differs")
    elif form == "personality-launch":
        require([image.get(address + i) for i in range(-12, 1)] ==
                [0x32, 0x20, 0xEF, 0x36, 0xED, 0x23, 0x36, 0x79, 0x2B, 0x01, 0x0F, 0x80, 0xE9],
                f"{site}: one-way working-bank handoff sequence differs")


def check_writers(plan, modules, extents, listings, image, symbols, pending=None):
    """Require complete writer-site coverage for the admitted link.

    For simple writes check the actual immediate BC operand. Multi-instruction
    writers pin the relocated source contract and enumerate its possible slots.
    Board replay independently observes slot and physical page on the active paths.
    """
    rows = []
    found = set()
    pending = {} if pending is None else pending
    require(not pending.keys() & plan["writers"].keys(), "pending writer is already admitted")
    for name, module in modules.items():
        for (area, offset), mnemonic in listings[name].items():
            extent = extents[name, area]
            site = f"{name}:{extent.name}:{offset:#x}"
            rule = plan["writers"].get(site, {})
            if mnemonic not in ("out", "outi", "otir", "outd", "otdr") and not (
                    mnemonic == "jp" and rule.get("form") == "personality-launch"):
                continue
            address = extent.address(offset)
            if (not rule and site not in pending and plan["objects"][name].get("driver") and
                    image.get(address) == 0xD3 and image.get(address + 1, 0) >= 16):
                rows.append({"site": site, "address": address, "port": image[address + 1],
                             "form": "port-immediate", "slots": []})
                continue
            found.add(site)
            if site in pending:
                require(native_identity(module, area) == pending[site],
                        f"{site}: pending driver writer no longer matches the reviewed area")
                rows.append({"site": site, "address": extent.address(offset), "pending": True})
                continue
            require(rule, f"{site}: unreviewed DAT/I/O writer")
            end = None
            if rule.get("generated_tail"):
                end = symbols["kos_boot_copies"] - extent.address(0)
                tail = plan["code_data"].get(f"{name}:{extent.name}:{end:#x}", {})
                require(tail.get("generator") == "boot-copies" and offset < end and
                        extent.address(end) + len(boot_copies(plan)) == extent.start + extent.size,
                        f"{site}: reset writer must precede the checked trailing copy table")
            require_observed_identity(module, area, offset, 2, native_identity(module, area, end=end),
                                      rule["identity"], f"{site}: stale writer contract")
            writer_span(rule, image, address, site, symbols)
            if "port" in rule and rule.get("form") != "port-immediate":
                port_at = address + rule["operand"]
                require(image.get(port_at - 1) == 1 and
                        (image.get(port_at, -1) | image.get(port_at + 1, -1) << 8) == rule["port"],
                        f"{site}: linked DAT port operand differs")
            slots = set(rule.get("slots", []))
            if "port" in rule:
                port = rule["port"]
                resolved_slots = {port & 255} if not port & 0x8000 and port & 255 < 16 else set()
                require(slots == resolved_slots, f"{site}: DAT slot list disagrees with linked port")
            if rule.get("boot"):
                require(plan["boot_seed"] and slots == set(range(16)),
                        f"{site}: incomplete boot establishment contract")
            else:
                require(not slots.intersection({1, 2, 7}), f"{site}: replaces protected system DAT slot")
            if 15 in slots and not rule.get("boot"):
                require(rule.get("common") and "working-load" in rule["contract"],
                        f"{site}: working common slot write lacks backing contract")
            require(rule.get("contract"), f"{site}: missing DAT writer contract")
            rows.append(dict(rule, site=site, address=address))
    require(found == plan["writers"].keys() | pending.keys(), "declared DAT writer is missing from linked instructions")
    return rows


def check_roots(plan, definitions, extents, symbols, image, literals, starts, guarded=None):
    """Verify selected-bank reach of all admitted roots and their actual entries."""
    rows = []
    for row in plan["roots"]:
        name = row["symbol"]
        require(name in definitions, f"unresolved root {name}")
        owner, area, _ = definitions[name]
        require(row.get("owner", owner) == owner, f"{name}: unexpected root owner {owner}")
        extent = extents[owner, area]
        contexts = root_contexts(plan["contexts"], row)
        address = symbols[name]
        require(guarded is None or address not in guarded, f"{name}: root bypasses switch guard")
        require(address not in literals,
                f"{name}: root targets non-executable literal {literals.get(address, '')}")
        require(starts.get(address) == extent,
                f"{name}: root target {address:#x} is not an instruction start in its linked contribution")
        for key in contexts:
            context = plan["contexts"][key]
            require(extent.role == "code" and executable(plan, extent.zone, context) and
                    address in image, f"{name}: selected bank cannot fetch {extent.zone} root in {key}")
            missing = sorted(zone for zone in plan["objects"][owner].get("data", [])
                             if not visible(plan, zone, context))
            require(not missing, f"{name}: root DATA {missing} absent in {key} context")
        rows.append(dict(row, address=symbols[name], zone=extent.zone, execution_contexts=list(contexts)))
    return rows


def prepared_binding(plan, spec, kind):
    """Encode a pinned view from its declared aperture, backing and slot."""
    window = plan["zones"][spec[kind + "_place"]]
    constants = plan["constants"]
    width = 2 if kind == "code" else 1
    index = spec[kind + "_view"]
    slot = window["slots"][0]
    require(len(window["pages"]) == width and slot in ((3,) if kind == "code" else (5, 6)),
            f"{spec[kind]}: invalid {kind.upper()} provider aperture")
    require(0 <= index < constants["SR_PINNED_MAX"], "invalid pinned view index")
    flag = constants["SR_OPEN"] | constants["SR_CODE"] | 1 if kind == "code" else 1
    object_row = constants["SR_APPLICATION_OBJECTS"] + index
    prepared = [flag, constants["SR_OWNER"], slot - (2 if kind == "code" else 3),
                0, object_row, slot, width, *window["pages"]]
    prepared.extend([0] * (constants["KOS_VIEW_SIZE"] - len(prepared)))
    return {"symbol": spec[kind], "zone": spec[kind + "_place"], "pages": window["pages"],
            "view": index, "id": index * 8 + 1, "prepared": prepared}


def provider_kinds(spec):
    """Return the declared CODE and DATA binding roles in stable order."""
    return tuple(kind for kind in ("code", "data") if kind in spec)


def provider_rows(plan, definitions, extents, symbols, objects):
    """Generate prepared provider rows from linked CODE/DATA targets and real backing.

    IDs, pinned view order and the row format are from the native runtime contract.
    All symbol addresses and covered page intervals are derived from the actual link.
    """
    result = {}
    for name, spec in plan["providers"].items():
        rows = {}
        for kind in provider_kinds(spec):
            if "driver_zone" in spec:
                zone = spec["driver_zone"]
                extent = next((extent for (owner, _), extent in extents.items()
                               if objects[owner].get("driver") and
                               extent.zone == zone and extent.role == kind), None)
                require(extent is not None and zone == spec[kind + "_place"],
                        f"{name}: selected driver binding has no linked {kind.upper()} in {zone}")
                rows[kind] = dict(prepared_binding(plan, spec, kind), address=extent.start)
                continue
            symbol = spec[kind]
            owner, area, _ = definitions[symbol]
            extent = extents[owner, area]
            require(symbols[symbol] in range(extent.start, extent.start + extent.size) and
                    extent.role == kind and extent.zone == spec[kind + "_place"],
                    f"{name}: wrong {kind.upper()} provider backing for {symbol}")
            rows[kind] = dict(prepared_binding(plan, spec, kind), address=symbols[symbol])
        require(not {"code", "data"} <= rows.keys() or
                rows["data"]["zone"] in objects[definitions[spec["code"]][0]].get("data", []),
                f"{name}: CODE provider lacks DATA dependency")
        result[name] = rows
    return result


def driver_exports(plan, providers, definitions, extents, symbols, starts):
    """Resolve recovery metadata only from linked, owned driver entries.

    Allocate endpoint numbers in manifest order, check that dependencies have
    already been installed at init time, and derive the CODE and DATA binding
    from their source object declarations. The logical PC is emitted only
    after the extent and instruction boundary pass.
    """
    manifests = plan.get("driver_manifests", {})
    order = plan.get("driver_order", ())
    code_bindings = {row["code"]["zone"]: row["code"]["id"]
                     for row in providers.values() if "code" in row}
    selected = {}
    result = {}
    publication_names, publication_groups = set(), set()
    require(len(order) <= systemgen.modpack.MAX_IMAGES, "driver manifest exceeds the loader image table")
    for name in order:
        manifest = manifests[name]
        owners = set(plan["driver_owners"][name])
        driver_code = {plan["objects"][owner]["place"] for owner in owners
                       if plan["objects"][owner]["place"] in code_bindings}
        require(len(driver_code) == 1, f"{name}: driver has inconsistent CODE backing")
        zone = next(iter(driver_code))
        data = {dep for owner in owners for dep in plan["objects"][owner].get("data", ())}
        bits = {"driver_state": 0x100, "driver_extension": 0x200}
        require(data <= bits.keys(), f"{name}: driver DATA lacks a prepared aperture")
        binding = code_bindings[zone] | sum(bits[dep] for dep in data)

        def entry(label):
            if label is None:
                return 0xFFFF
            symbol = "_" + label
            require(symbol in definitions, f"{name}: missing linked entry {symbol}")
            owner, area, _ = definitions[symbol]
            extent = extents.get((owner, area))
            address = symbols[symbol]
            require(owner in owners and extent and extent.zone == zone and
                    starts.get(address) == extent,
                    f"{name}: {symbol} lacks its linked CODE view or instruction boundary")
            return address & 65535

        endpoints = []
        for row in manifest["endpoints"]:
            key = row["class"], row["instance"]
            require(key not in selected and len(selected) < systemgen.modpack.MAX_IMAGES,
                    f"{name}: duplicate endpoint {key} or table overflow")
            selected[key] = len(selected) + 1
            flags = row["flags"] | (2 if row.get("release") else 0) | (4 if row.get("events") else 0)
            require(flags & ~systemgen.modpack.EP_FLAGS == 0, f"{name}: unsupported endpoint flags")
            endpoints.append(dict(row, flags=flags, number=selected[key], dispatch=entry(row["dispatch"])))
        # The boot loader publishes this image's endpoints before lookup.
        # Self-dependencies are valid while forward dependencies still refuse.
        dependencies = []
        for row in manifest["resolved_depends"]:
            key = row["class"], row["instance"]
            number = selected.get(key, 0)
            require(number or row.get("optional"), f"{name}: dependency {key} is not installed")
            dependencies.append(dict(zip(("class", "instance", "number"), (*key, number))))
        publications = []
        owned = {(row["class"], row["instance"]): row["number"] for row in endpoints}
        for row in manifest["publishes"]:
            key = row["endpoint"]["class"], row["endpoint"]["instance"]
            path = row["path"]
            require(key in owned and (path == "/fs" or path.startswith("/dev/")),
                    f"{name}: invalid owned publication {path}")
            folded = path.lower()
            require(folded not in publication_names, f"{name}: duplicate publication {path}")
            publication_names.add(folded)
            if folded.startswith("/dev/") and "/" in folded[5:]:
                publication_groups.add(folded.rsplit("/", 1)[0])
            publications.append({"name": path[4:] if path.startswith("/dev/") else path,
                                 "type": systemgen.modpack.TYPES[row["type"]],
                                 "number": owned[key], "object": row["object"]})
        bulk_extents = [extent for (owner, _), extent in extents.items()
                        if owner in owners and extent.zone in ("driver_cache", "driver_font")]
        bulk_size = sum(extent.size for extent in bulk_extents)
        bulk = {"driver_cache": 1, "driver_font": 2}[bulk_extents[0].zone] if bulk_extents else 0
        require(not bulk_extents or len({r.zone for r in bulk_extents}) == 1,
                f"{name}: one driver cannot own unrelated bulk extents")
        result[name] = {"boot": entry(manifest.get("boot")), "init": entry(manifest.get("init")), "binding": binding,
                        "bulk": bulk, "bulk_size": bulk_size, "endpoints": endpoints,
                        "dependencies": dependencies, "publications": publications}
    require(len(publication_names) + len(publication_groups) <= systemgen.modpack.NS_TABLE_ROWS,
            "driver publications and grouping paths exceed the namespace table")
    return result


def check_driver_api(plan, definitions, extents, symbols, image, starts):
    """Bind the immutable driver callback table and private VDP stack."""
    exports = ("_api_call", "_api_copy_in", "_api_copy_out", "_api_move", "_api_bulk_read",
               "_api_bulk_write", "_api_console_putc", "_api_console_poll", "_api_console_getc",
               "_api_irq_claim", "_api_irq_release", "_api_event_post", "_api_bulk_map",
               "_ipc_bulk_unmap", "_api_bulk_copy_out", "_api_borrow", "_api_borrow_release",
               "_api_borrowed")
    table = symbols["_ipc_api"]
    owner = extents[definitions["_ipc_api"][:2]]
    require(owner.role == "const" and owner.zone == "nucleus" and
            owner.contains(table) and owner.contains(table + 2 * len(exports) - 1),
            "driver API table is not entirely in fixed nucleus constants")
    for index, name in enumerate(exports):
        address = symbols[name]
        code = starts.get(address)
        at = table + 2 * index
        require(code and code.zone in ("nucleus", "common") and
                image.get(at) == address & 255 and image.get(at + 1) == address >> 8,
                f"driver API slot {index} lacks its fixed callback {name}")
    stack = []
    if "v9958" in plan["driver_owners"]:
        low, high = (symbols[name] for name in ("_v9958_alt_stack", "_v9958_alt_stack_top"))
        state = extents[definitions["_v9958_alt_stack"][:2]]
        require(state.zone == "driver_state" and state.contains(low) and state.contains(high - 1) and
                low < high, "VDP private stack is not wholly in primary canonical DATA")
        stack = [low, high]
    return {"table": table, "entries": len(exports), "vdp_stack": stack,
            "callbacks": {name: symbols[name] for name in exports}}


def check_irq_writer_keys(symbols, image, writers):
    """Check the IRQ mirror/OUT repair table against actual linked writers."""
    keys = (("sr_map_code3_out", 3), ("sr_map_code4_out", 4),
            ("sr_map_data5_out", 5), ("sr_map_data6_out", 6),
            ("copy_dst_out", 0x86), ("copy_src_out", 0x85),
            ("copy_restore_src_out", 0x85), ("copy_restore_dst_out", 0x86))
    expected = []
    slots = {row["address"]: row.get("slots", ()) for row in writers}
    start = symbols["ipc_irq_writer_keys"]
    end = symbols["ipc_irq_writer_keys_end"]
    for symbol, repair in keys:
        address = symbols[symbol]
        require(repair & 7 in slots.get(address, ()), f"IRQ repair target {symbol} is not its DAT writer")
        expected.extend((address & 255, address >> 8, repair))
    require([image.get(at) for at in range(start, end)] == expected,
            "IRQ repair entries differ from their verified writer addresses")
    return start, end


def driver_code_operands(plan, symbols, image, starts, pointers):
    """Bind specific non-call CODE operands to their linked consumers.

    Verify the encoded IM2 producer, range-only references and each driver
    IRQ claim separately from ordinary executable targets.
    The display's single CODE immediate write is bounded in its own entry.
    """
    used = set()
    by_site = {row["site"]: row for row in pointers}

    def word(name, addend=0):
        return ((symbols[name] + addend) & 65535).to_bytes(2, "little")

    def read(start, size):
        return bytes(image.get(at, 0) for at in range(start, start + size))

    def operand(site, target, mode=2):
        row = by_site.get(site)
        require(row and row["target"] == target and row["mode"] == mode and row["width"] == operand_width(mode),
                f"CODE reference at {site:#x} does not match its linked consumer")
        used.add(site)
        return row

    def read_at(name, offset, expected):
        at = symbols[name] + offset
        require(read(at, len(expected)) == expected, f"{name}: CODE reference consumer changed")

    def one(reference, *, owner=""):
        rows = [row["site"] for row in pointers if row["target"] == symbols[reference] and
                row["operand"].startswith(owner)]
        require(len(rows) == 1, f"{reference}: expected one linked reference from {owner}")
        return rows[0]

    vector = symbols["irq_vector_page"]
    fallback = symbols["irq_ff_unexpected"]
    read_at("irq_vector_page", 255, word("irq_ff_unexpected"))
    operand(vector + 255, fallback)
    init = symbols["_irq_arch_init"]
    expected = bytes.fromhex("f3 21") + word("irq_ff_unexpected") + bytes.fromhex("7d 4c 21")
    expected += word("irq_vector_page") + bytes.fromhex("06 80 77 23 71 23 10 fa")
    operand(init + 2, fallback)
    for offset, name in ((0, "irq_ctc0_stub"), (4, "irq_ctc2_stub"), (6, "irq_ctc3_stub"),
                         (255, "irq_ff_unexpected")):
        operand(init + len(expected) + 1, symbols[name])
        expected += b"\x21" + word(name) + b"\x22" + word("irq_vector_page", offset)
    expected += bytes([0x3E, vector >> 8, 0xED, 0x47, 0xED, 0x5E, 0xFB, 0xC9])
    read_at("_irq_arch_init", 0, expected)

    for name, base in (("_irq_kernel_code_end", "irq"), ("_kos_personality_switch_end", "personality")):
        sites = sorted(row["site"] for row in pointers
                       if row["symbol"] == name and row["operand"].startswith(base + ":"))
        require(len(sites) == 2, f"{name}: expected both halves of the range operand")
        low, high = sites
        operand(low, symbols[name], 0x0B)
        operand(high, symbols[name], 0x8B)
        boundary = word(name)
        require(high == low + 3 and image[low - 1] == 0xD6 and image[high - 1] == 0xDE and
                image[low] == boundary[0] and image[high] == boundary[1],
                f"{name}: range-only address must be a split SUB/SBC operand")

    lower = one("_kos_personality_switch", owner="personality:")
    operand(lower, symbols["_kos_personality_switch"])
    require(read(lower - 1, 7) == b"\x01" + word("_kos_personality_switch") + bytes.fromhex("7b 91 7a 98"),
            "personality lower bound is not consumed by its range comparison")

    site = one("_ipc_irq_trampoline", owner="ipc:")
    operand(site, symbols["_ipc_irq_trampoline"])
    require(read(site - 1, 9) == b"\x11" + word("_ipc_irq_trampoline") + bytes.fromhex("dd 7e ff cd") +
            word("_irq_claim"), "IPC fixed IRQ trampoline is not supplied to irq_claim")

    # Match each compiled claim's actual operand, IRQ selector and CALL. The
    # ordinary callback check independently pins its API-field load and area.
    for consumer, offset, key, target, zone, mode, prefix, thunk in (
        ("_timer_driver_init", 0x19, "drv_timer_driver:_DRIVER_SMALL:0x152",
         "_timer_irq_handler", "driver_small", 2, "c5 01 00 00 c5 3e 02 e5 fd e1 cd", "iy"),
        ("_timer_driver_init", 0x3c, "drv_timer_driver:_DRIVER_SMALL:0x175",
         "_timer_event_irq_handler", "driver_small", 2, "21 00 00 e5 3e 03 69 60 cd", "hl"),
        ("_v9958_driver_dispatch", 0x8b, "drv_v9958_driver:_DRIVER_UI:0x765",
         "_v9958_vblank_irq", "driver_ui", 0, "21 00 00 e5 3e 06 69 60 cd", "hl"),
        ("_irqx_dispatch", 0x1e, "drv_ipc_irqx:_DRIVER_UI:0x1f9",
         "_irqx_handler", "driver_ui", 0, "21 00 00 e5 af 69 60 cd", "hl"),
        ("_ipc_irqx_init", 0x1d, "drv_ipc_irqx:_DRIVER_UI:0x241",
         "_irqx_handler", "driver_ui", 0, "21 00 00 e5 af 69 60 cd", "hl"),
    ):
        if key.partition(":")[0] not in plan["objects"]:
            continue
        site = symbols[consumer] + offset
        row = operand(site, symbols[target], mode)
        body = b"\x11" + word(target) + bytes.fromhex(prefix) + word("___sdcc_call_" + thunk)
        named = (row["symbol"], row["addend"]) == (target, 0) if mode == 2 else row["symbol"] == "_DRIVER_UI"
        require(row["operand"] == key and row["target_zone"] == zone and named and
                read(site - 1, len(body)) == body,
                f"{key}: IRQ claim does not match the linked consumer, provider or selector")

    if "v9958" in plan["driver_owners"]:
        patches = [row["site"] for row in pointers if row["operand"].startswith("drv_v9958_io:")]
        require(len(patches) == 1, "VDP CODE patch needs one exact linked operand")
        site = patches[0]
        patched = image[site] + 256 * image[site + 1] + (site & ~65535)
        operand(site, patched, 0)
        require(image[site - 1] == 0x32 and read(patched - 1, 4) == bytes.fromhex("26 00 7e d3") and
                starts.get(site - 1) == starts.get(patched - 1),
                "VDP CODE write does not name its own expansion-page immediate")

    if "_romfs_endpoint_entry" in symbols:
        # The ROMFS endpoint row's register entry: stored only into endpoint
        # row 15's entry word, and linked in the ROMFS provider's CODE group.
        entry = symbols["_romfs_endpoint_entry"]
        site = one("_romfs_endpoint_entry", owner="romfs_endpoint:")
        operand(site, entry)
        require(read(site - 1, 6) == b"\x21" + word("_romfs_endpoint_entry") + b"\x22" +
                word("_ipc_ep", 15 * 8 + 4) and
                starts[entry].zone == plan["providers"]["romfs"]["code_place"],
                "ROMFS endpoint entry is not published in its endpoint row from its CODE group")
    trap = one("kos_process_return_trap", owner="process_launch:")
    operand(trap, symbols["kos_process_return_trap"], 0)
    expected = (bytes.fromhex("ed 7b") + word("kos_proc_stack_top") + b"\x21" +
                word("kos_process_return_trap") + bytes.fromhex("e5 2a") + word("kos_proc_entry") +
                bytes.fromhex("e5 21 80 00 fb c9"))
    require(read(trap - 5, len(expected)) == expected and
            starts[symbols["kos_process_return_trap"]].zone == "common",
            "process launch does not push the common return trap on its child stack")
    vectors = [("_kos_process_page_zero_vector", 0x30), ("_kos_view_vector", 0x28),
               ("_kos_process_nmi_vector", 0x66)]
    if "_kos_process_rst20_vector" in symbols:
        # The RST 20h channel-call template: a linked JP kos_call_entry.
        rst20 = symbols["_kos_process_rst20_vector"]
        require(read(rst20, 3) == b"\xc3" + word("kos_call_entry"),
                "_kos_process_rst20_vector: template is not JP kos_call_entry")
        vectors.append(("_kos_process_rst20_vector", 0x20))
    for name, vector in vectors:
        site = one(name, owner="process_exec:")
        operand(site, symbols[name])
        expected = bytes([0x21, 3, 0, 0xE5, 0x2E, vector, 0xE5, 0xC5, 0x11]) + word(name)
        expected += bytes.fromhex("6c cd") + word("_kos_driver_copy")
        require(read(site - 9, len(expected)) == expected,
                f"{name}: encoded transfer is not copied to its declared child vector")
    return used


def bootstrap_bytes(plan, providers):
    """Compose boot records with disjoint slots and explicitly reserved backing.

    First assign both provider kinds to their declared pinned slots. Emit a
    corresponding system object for each view, then append the unique image
    page reservations. Empty slots stay zero until acquired by their owner.
    """
    spec = plan["bootstrap"]
    constants = plan["constants"]
    views = [[0] * constants["KOS_VIEW_SIZE"] for _ in range(constants["SR_PINNED_MAX"])]
    objects = [[0] * constants["SR_OBJECT_SIZE"] for _ in range(constants["SR_BOOT_OBJECTS"])]
    reserved = sorted({page for name in spec["reserve"] for page in plan["zones"][name]["pages"]})
    for provider in providers.values():
        for row in provider.values():
            index, pages = row["view"], row["pages"]
            require(not any(views[index]) and set(pages) <= set(reserved),
                    f"{row['symbol']}: duplicate pinned slot or unreserved boot backing")
            views[index] = row["prepared"]
            width = len(pages) * plan["page"]
            record = [1, 0, 1, len(pages), 0, 2, width & 255, width >> 8, *pages]
            objects[index][:len(record)] = record
    for index, zone in spec.get("objects", []):
        pages = plan["zones"][zone]["pages"]
        require(0 <= index < len(objects) and not any(objects[index]) and set(pages) <= set(reserved),
                f"{zone}: invalid standalone boot object backing")
        width = len(pages) * plan["page"]
        record = [1, 0, 1, len(pages), 0, 2, width & 255, width >> 8, *pages]
        objects[index][:len(record)] = record
    manager = providers[spec["manager"]]
    return bytes([manager["code"]["id"], manager["data"]["id"],
                  *(value for row in views + objects for value in row), *reserved, 0])


def bootstrap_include(plan):
    """Apply the boot record encoder to the compile-time placement declaration."""
    providers = {name: {kind: prepared_binding(plan, spec, kind) for kind in provider_kinds(spec)}
                 for name, spec in plan["providers"].items()}
    data = bootstrap_bytes(plan, providers)
    return "".join("\t.db\t" + ",".join(f"0x{byte:02X}" for byte in data[at:at+12]) + "\n"
                   for at in range(0, len(data), 12))


def binding_constants(plan, *, c=False):
    """Emit pinned view IDs and table offsets, leaving call addresses to sdld."""
    lines = []
    encodings = plan["providers"] | plan.get("driver_bindings", {})
    for name, spec in encodings.items():
        for kind in provider_kinds(spec):
            binding = prepared_binding(plan, spec, kind)
            prefix = f"KOS_BIND_{name.upper()}_{kind.upper()}"
            if c:
                lines.append(f"#define {prefix}_ID {binding['id']}u")
            else:
                lines.extend((f"{prefix}_ID = {binding['id']}",
                              f"{prefix}_ROW = {binding['view']} * KOS_VIEW_SIZE"))
    if c and "driver_owners" in plan:
        bulk_objects = {zone for _, zone in plan["bootstrap"]["objects"]}
        for name in ("font", "cache"):
            zone = "driver_" + name
            pages = plan["zones"][zone]["pages"]
            values = ", ".join(f"0x{page:02x}u" for page in pages)
            lines.append(f"#define KOS_DRIVER_{name.upper()}_PAGES {{ {values} }}")
            lines.append(f"#define KOS_DRIVER_{name.upper()}_BOOT_PAGES "
                         f"{len(pages) if zone in bulk_objects else 0}u")
    elif "driver_owners" in plan:
        rows = [prepared_binding(plan, encodings[name], "code")
                for name in ("driver_file", "driver_ui", "driver_small")]
        require(all(row["pages"][1] == row["pages"][0] + 1 for row in rows),
                "driver CODE fast binding requires consecutive physical pages")
        biases = {(row["pages"][0] - ((row["id"] >> 2) | (row["id"] << 6))) & 255 for row in rows}
        require(len(biases) == 1, "generated CODE IDs do not encode the driver page pairs")
        lines.append(f"KOS_DRIVER_CODE_PAGE_BIAS = {biases.pop()}")
        lines.append(f"KOS_DRIVER_STATE_PAGE = {plan['zones']['driver_state']['pages'][0]}")
    return "\n".join(lines) + "\n"


def boot_copies(plan):
    """Return ROM/SRAM copy pairs and sentinel. Page zero is synthesized by reset."""
    pairs = sorted({(source, target) for zone, sources in plan["rom_load"].items()
                    if zone != "page0" for source, target in zip(sources, plan["zones"][zone]["pages"])})
    require(len({target for _, target in pairs}) == len(pairs), "duplicate SRAM copy backing")
    return [*(value for pair in pairs for value in pair), 255]


def boot_table_include(values):
    """Emit a byte-only assembler directive for a validated reset table."""
    return "\t.db\t" + ",".join(f"0x{byte:02X}" for byte in values) + "\n"


def check_reservations(plan, extents, symbols):
    """Validate existing fixed/ISR stacks and the common packed byte ceiling."""
    limits = plan["constants"]
    common = sum(extent.size for extent in extents.values()
                 if extent.zone == "common" and not extent.absolute)
    require(common <= limits["KOS_COMMON_CEILING"], "common areas exceed packed ceiling")
    if "ipc_ep" in symbols:
        # The channel tables are addressed with 8-bit offsets; the assembler
        # proves each stays inside one page from a 256-byte aligned base
        # (kernel/ipc/ipc_call.asm), which the link must supply.
        require(symbols["ipc_ep"] % 256 == 0, "_IPC_TABLES does not start on a 256-byte boundary")
    if "sr_code_frames" in symbols:
        # SR_FRAME (kernel/memory/view_core.inc) adds 8-bit offsets to the
        # frame base: the frame tables must not cross a 256-byte page.
        require(symbols["sr_code_frames"] // 256 == (symbols["sr_frames_end"] - 1) // 256,
                "_VIEW_FRAMES crosses a 256-byte page")
    stacks = {}
    for role, low, high in (
            ("driver_stack", "KOS_DRIVER_STACK_BASE", "KOS_DRIVER_STACK_TOP"),
            ("isr_stack", "KOS_IRQ_ISR_STACK_BASE", "KOS_IRQ_ISR_STACK_TOP")):
        span = [limits[low], limits[high]]
        require(plan["zones"][role]["range"] == span, f"changed {role} reservation")
        stacks[role] = span
    if "irq_isr_stack" in symbols:
        require(stacks["isr_stack"] == [symbols["irq_isr_stack"], symbols["irq_isr_stack_top"]],
                "linked ISR stack differs from the platform reservation")
    if "kos_system_stack_bottom" in symbols:
        low, high = (symbols["kos_system_stack_" + bound] for bound in ("bottom", "top"))
        if plan["profile"] == "production":
            require(low == limits["KOS_IRQ_STACK_TOP"] and high == limits["KOS_STACK_INIT_SP"],
                    "boot stack outside the common startup reservation")
            stacks["boot_foreground"] = [low, high or 65536]
        else:
            require(high - low == 1024 and plan["zones"]["fixed_stack"]["range"][0] <= low <
                    high <= plan["zones"]["fixed_stack"]["range"][1], "fixture system stack outside reservation")
            stacks["fixture_foreground"] = [low, high]
    return {"stacks": stacks, "common_packed": common}


def check_nucleus_map(plan, areas, symbols, definitions, extents):
    """Check production's reservations, diagnostic CODE and stable staging DATA.

    Reuse the shared geometry and table checks, then resolve diagnostic and
    copy-window support symbols through their actual placed contributions.
    Static device exclusions and driver-specific checks are independent.
    """
    constants = plan["constants"]
    mapcheck.check_reservations(areas, symbols, constants, constants)
    mapcheck.check_table_sizes(symbols, ROOT)
    names = set(mapcheck.DIAG_BANK7_ROUTINES) | {name for name in definitions
                                               if name.startswith("_kos_diag_")}
    for name in sorted(names):
        require(name in definitions, f"missing diagnostic entry {name}")
        owner, area, _ = definitions[name]
        extent = extents[owner, area]
        require(extent.role == "code" and extent.contains(symbols[name]) and
                plan["zones"][extent.zone]["banks"] == ["system"],
                f"{name}: diagnostic must execute in system-bank CODE")
    for name, role, width in (("_rom_access_copy", "code", 1),
                              ("_rom_access_staging", "data", constants["KOS_ROMFS_STAGING_SIZE"]),
                              ("_vfs_workspace", "data", 1)):
        owner, area, _ = definitions[name]
        extent = extents[owner, area]
        require(extent.role == role and extent.zone == "nucleus" and
                extent.contains(symbols[name]) and extent.contains(symbols[name] + width - 1),
                f"{name}: copy-window support must stay in the nucleus")


def indirect_sites(modules, extents, listings):
    """List exact register-dispatched JP sites separately from direct edges."""
    result = []
    identities = {}
    for name, module in modules.items():
        for (area, offset), mnemonic in listings[name].items():
            if mnemonic != "jp":
                continue
            data = module.images[area]
            opcode = data[offset]
            if opcode == 0xE9 or (opcode in (0xDD, 0xFD) and data.get(offset + 1) == 0xE9):
                origin = name, area
                extent = extents[origin]
                if origin not in identities:
                    identities[origin] = native_identity(module, area)
                result.append({"object": name, "zone": extent.zone, "site": extent.address(offset),
                               "operand": f"{name}:{extent.name}:{offset:#x}",
                               "opcode": bytes(data[offset + i] for i in range(1 if opcode == 0xE9 else 2)).hex(),
                               "identity": identities[origin]})
    return result


def register_returns(modules, extents, lengths, sites, guarded):
    """Bind SDCC callee-cleanup returns to the return word on the active stack.

    A candidate must load HL with POP and reach JP (HL) through contiguous
    stack discards only. Guard the interior against independent linked entry.
    Register callbacks, index-register jumps and private stack switches need
    their own contracts.
    """
    endings = {name: {(area, at + size): at for (area, at), size in rows.items()}
               for name, rows in lengths.items()}
    returns = set()
    for row in sites:
        if row["opcode"] != "e9" or row["site"] in guarded:
            continue
        name = row["object"]
        module = modules[name]
        section, offset = row["operand"].split(":")[1:]
        address = int(offset, 0)
        area = next((i for i, (zone, *_rest) in enumerate(module.areas) if zone == section), None)
        if area is None:
            continue
        extent = extents[name, area]
        previous = endings[name]
        start = address
        while (area, start) in previous:
            at = previous[area, start]
            if start - at != 1:
                break
            opcode = module.images[area][at]
            if opcode == 0xE1:
                for byte in range(extent.address(at + 1), row["site"] + 1):
                    guarded[byte] = row["operand"]
                returns.add(row["site"])
                break
            if opcode not in (0xC1, 0xD1, 0xF1, 0x33):
                break
            start = at
    return returns


def driver_stack_returns(plan, extents, listings, image, symbols, starts, sites, guarded):
    """Verify the VDP private-stack switches and their saved stack returns.

    All three render entries save the actual continuation before changing SP.
    The restoring sequence must reload that same SP and PC before jumping.
    The caller has primary DATA throughout, as checked for the object and its
    direct entries by the DATA-edge validator.
    """
    resumes = set()
    switches = set()
    names = (("_v9958_char_putc", "_v9958_char_write", "_v9958_render_transaction")
             if "v9958" in plan["driver_owners"] else ())
    word = lambda name: list((symbols[name] & 65535).to_bytes(2, "little"))
    for name in names:
        save_pc = bytes([0xC1, 0xED, 0x43, *word("_v9958_alt_ret")])
        save_and_select = bytes([0xED, 0x73, *word("_v9958_alt_saved_sp"),
                                 0x31, *word("_v9958_alt_stack_top")])
        restore = bytes([0xED, 0x7B, *word("_v9958_alt_saved_sp"), 0x2A, *word("_v9958_alt_ret"),
                         0xED, 0x5B, *word("_v9958_alt_result"), 0xE9])
        entry = symbols[name]
        source = starts[entry]
        final = next((row["site"] for row in sites
                      if entry < row["site"] and starts.get(row["site"]) == source), None)
        require(final is not None, f"{name}: missing private-stack return")
        emitted = bytes(image.get(at, 0) for at in range(entry, final + 1))
        pivot = entry + emitted.find(save_and_select)
        undo = final - len(restore) + 1
        require(emitted.startswith(save_pc) and emitted.count(save_and_select) == 1 and
                emitted.endswith(restore) and all(starts.get(at) == source for at in (pivot, undo, final)),
                f"{name}: driver stack switch does not restore its exact saved continuation")
        guarded.update({at: name for at in range(undo + 1, final + 1)})
        resumes.add(final)
        switches.update((pivot + 4, undo))
    observed = set()
    for name, declared in plan["objects"].items():
        if not declared.get("driver"):
            continue
        for (area, offset), mnemonic in listings[name].items():
            at = extents[name, area].address(offset)
            if mnemonic == "ld" and (image.get(at) == 0x31 or
                                      (image.get(at), image.get(at + 1)) == (0xED, 0x7B)):
                observed.add(at)
    require(observed == switches, "driver CODE has an undeclared private stack switch")
    return resumes


def driver_callback_sites(plan, modules, extents, symbols, image, edges, sites, api, drivers):
    """Check every compiled consumer of the register-call and callback tails.

    The declaration names the API field or the owner of the dynamic target.
    Pin the source area and its relocations after reviewing the register load
    and provider publication, then check that all linked consumers match that
    declaration. No per-export dispatch table is emitted into the image.
    """
    thunks = {symbols["___sdcc_call_hl"]: ("___sdcc_call_hl", b"\xE9"),
              symbols["___sdcc_call_iy"]: ("___sdcc_call_iy", b"\xFD\xE9")}
    roles = {"irq-registry": "irq", "driver-boot": "ipc", "driver-init": "ipc"}
    by_site = {row["operand"]: row for row in sites}
    references = [row for row in edges if row["target"] in thunks]
    require(all(row["kind"] == "call" and "operand" in row for row in references),
            "compiler register thunk is used outside a direct CALL")
    calls = {row["operand"]: row for row in references}
    matched, tails, checked = set(), set(), []

    for scope, bound in plan["driver_callbacks"].items():
        owner, section = scope.split(":")
        module = modules[owner]
        area = next(i for i, row in enumerate(module.areas) if row[0] == section)
        extent = extents[owner, area]
        require(extent.role == "code" and native_identity(module, area) == bound["identity"],
                f"{scope}: callback instruction or relocation identity differs")
        for offset, (thunk, role) in bound.get("calls", {}).items():
            key = f"{scope}:{offset}"
            row = calls.get(key)
            require(row is not None and row["kind"] == "call" and row["symbol"] == thunk and
                    row["target"] == symbols[thunk], f"{key}: callback must reach its declared CALL thunk")
            if plan["objects"][owner].get("driver"):
                require(role in api["callbacks"], f"{key}: unknown fixed callback {role}")
                targets = [api["callbacks"][role]]
            else:
                require(roles.get(role) == owner, f"{key}: no runtime target owner for {role}")
                if role == "irq-registry":
                    claims = [edge for edge in edges if edge.get("symbol") == "_irq_claim"]
                    require(len(claims) == 1 and claims[0]["operand"].startswith("ipc:"),
                            "IRQ registry has an undeclared callback producer")
                    targets = [symbols["_ipc_irq_trampoline"]]
                else:
                    field = role.split("-")[1]
                    targets = [row[field] for row in drivers.values() if row[field] != 65535]
            matched.add(key)
            checked.append({"site": key, "role": role, "targets": targets})
        for offset, fields in bound.get("tails", {}).items():
            key = f"{scope}:{offset}"
            row = by_site.get(key)
            require(row and plan["objects"][owner].get("driver") and fields and
                    all(field in api["callbacks"] for field in fields),
                    f"{key}: driver tail does not name fixed callback fields")
            at = row["site"]
            entry = at - 17 if owner == "drv_iocfat_cfile" else at
            incoming = [edge for edge in edges if edge["target"] == entry]
            offsets = [image[edge["site"] - 2] for edge in incoming
                       if edge["kind"] == "call" and image.get(edge["site"] - 3) == 0x3E]
            if owner == "drv_iocfat_cfile":
                require(sorted(offsets) == [8, 10] and len(incoming) == 2 and
                        fields == ["_api_bulk_read", "_api_bulk_write"],
                        f"{key}: cache thunk requires its two bounded API selectors")
            elif owner == "drv_sound_io":
                require(len(incoming) == 1 and incoming[0]["kind"] == "call" and
                        incoming[0]["operand"].startswith(scope + ":") and fields == ["_api_copy_in"],
                        f"{key}: sound's local call must load copy_in")
            else:
                require(not incoming, f"{key}: direct entry would bypass callback address setup")
            tails.add(at)
            checked.append({"site": key, "role": "driver-tail", "targets": [api["callbacks"][f] for f in fields]})

    require(matched == calls.keys(), "register CALL thunks have undeclared linked consumers")
    for at, (name, code) in thunks.items():
        require(bytes(image.get(at + k, 0) for k in range(len(code))) == code,
                f"{name}: compiler register thunk differs from its linked instruction")
    return tails | thunks.keys(), checked


def verify_link(plan, paths, map_path, hex_path, *, config=CONFIG, production_image=False,
                system=None, ioc_phase=False):
    """Compare to the authoritative plan, then verify linked artifacts read-only."""
    return _verify_resolved(validate_plan(plan, config, system=system, ioc_phase=ioc_phase),
                            paths, map_path, hex_path,
                            production_image=production_image)


def verify_pending_link(plan, paths, map_path, hex_path, *, config=CONFIG, system=None):
    """Audit an incomplete production graph without issuing a packable receipt."""
    plan = validate_plan(plan, config, system=system)
    require(plan["profile"] == "production" and plan["pending"] and plan["pending_graph"],
            "pending audit requires explicit production residuals")
    return _verify_resolved(plan, paths, map_path, hex_path, production_image=True,
                            pending=plan["pending_graph"])


def _verify_resolved(plan, paths, map_path, hex_path, *, production_image=False, pending=None):
    """Reopen the linked artifacts and verify their placement without rebuilding.

    Correlate declarations, exact object ownership, symbols, emitted instructions,
    relocations and selected-bank reachability. Return a deterministic receipt
    with explicit open indirect obligations. No artifact is modified.
    """
    require(bool(plan["pending"]) == (pending is not None),
            "cannot certify an incomplete kernel placement profile")
    modules = read_objects(plan, paths)
    definitions = inspect_objects(plan, modules)
    check_unresolved(plan, modules, definitions)
    areas, symbols = mapcheck.parse_map(map_path.read_text())
    image = ihx.parse_ihx(hex_path.read_text(), top=0x100000)
    extents = contributions(plan, modules, areas)
    symbol_bindings(definitions, extents, symbols)
    located_drivers = {symbol for symbol, (name, area, _) in definitions.items()
                       if plan["objects"][name].get("driver") and (name, area) in extents and
                       extents[name, area].zone.startswith("driver_")}
    mapcheck.check_symbol_exclusions(symbols, production=production_image,
                                    located_drivers=located_drivers)
    if plan["profile"] == "production":
        check_nucleus_map(plan, areas, symbols, definitions, extents)
        require(symbols.get("_irq_kernel_code_end") == sum(areas["_CODE"]),
                "IRQ fixed-handler limit must equal the exclusive linked CODE end")
    check_emitted(modules, extents, image)
    listings, lengths, code_data = {}, {}, []
    for path in paths:
        module = modules[path.stem]
        listing = instruction_rows(module, path.with_suffix(".lst"), extents)
        code_data.extend(classify_code_data(plan, module, extents, listing))
        listings[path.stem] = listing[0]
        lengths[path.stem] = listing[2]
    require({row["site"] for row in code_data} == plan["code_data"].keys(),
            "declared executable-area data directive missing from the link")
    literals, switches, guarded = code_data_ranges(code_data)
    # Full link addresses distinguish contributions that share a logical window.
    starts = {extents[name, area].address(offset): extents[name, area]
              for name, instructions in listings.items() for area, offset in instructions}
    indirect = indirect_sites(modules, extents, listings)
    returns = register_returns(modules, extents, lengths, indirect, guarded) if plan.get("driver_order") else set()
    stack_resumes = (driver_stack_returns(plan, extents, listings, image, symbols, starts, indirect, guarded)
                     if plan.get("driver_order") else set())
    if plan.get("driver_order"):
        prologue = symbols["___sdcc_enter_ix"]
        guarded.update({at: "___sdcc_enter_ix" for at in range(prologue + 1, prologue + 10)})
    roots = check_roots(plan, definitions, extents, symbols, image, literals, starts, guarded)
    residual = {} if pending is None else pending
    edges = check_edges(plan, modules, definitions, extents, symbols, image, listings, literals,
                        starts, switches, guarded, residual.get("edges"))
    writers = check_writers(plan, modules, extents, listings, image, symbols, residual.get("writers"))
    pointers = [edge for edge in edges if edge["kind"] == "code-pointer"]
    providers = provider_rows(plan, definitions, extents, symbols, plan["objects"])
    drivers = driver_exports(plan, providers, definitions, extents, symbols, starts)
    driver_api = check_driver_api(plan, definitions, extents, symbols, image, starts) if drivers else None
    switch_dispatches = {row["address"] - int(row["site"].rsplit(":", 1)[1], 0) + row["dispatch"]
                         for row in code_data if row["kind"] == "jump-table"}
    bound_pointers = set()
    bound_registers = set()
    callbacks = []
    if driver_api:
        bound_pointers.update(driver_code_operands(plan, symbols, image, starts, pointers))
        lo, hi = check_irq_writer_keys(symbols, image, writers)
        bound_pointers.update(range(lo, hi, 3))
        lo = driver_api["table"]
        bound_pointers.update(range(lo, lo + 2 * driver_api["entries"], 2))
        bound_registers.update(row["address"] for row in writers if row.get("form") == "personality-launch")
        require(bytes(image.get(prologue + offset, 0) for offset in range(10)) ==
                bytes.fromhex("e1dde5dd210000dd39e9") and
                all(row["kind"] == "call" for row in edges if row["target"] == prologue),
                "SDCC frame prologue does not return to its direct CALL continuation")
        bound_registers.add(prologue + 9)
        callback_sites, callbacks = driver_callback_sites(plan, modules, extents, symbols, image, edges,
                                                          indirect, driver_api, drivers)
        bound_registers.update(callback_sites)
    if pending is not None or drivers:
        opened_registers = {row["operand"]: [row["opcode"], row["identity"]] for row in indirect
                            if not drivers or row["site"] not in switch_dispatches | returns | stack_resumes |
                            bound_registers}
        opened_pointers = {row["operand"]: [row["symbol"], row["addend"], row["target_zone"],
                                           row["mode"], row["width"]]
                           for row in pointers if row["site"] not in bound_pointers}
        require(opened_registers == residual.get("register", {}),
                "pending register transfers differ from the linked graph" if pending is not None else
                f"unbound register transfers: {', '.join(opened_registers)}")
        require(opened_pointers == residual.get("pointers", {}),
                "pending CODE pointers differ from the linked graph" if pending is not None else
                f"unbound CODE pointers: {', '.join(opened_pointers)}")
    if plan["boot_seed"]:
        start = symbols[plan["boot_seed"]]
        actual = [image.get(start + offset) for offset in range(16)]
        require(actual == plan["contexts"]["system"]["pages"],
                "linked boot writes do not establish declared DAT backing")
    artifacts = {p.name: sha(p) for p in (map_path, hex_path, *paths,
                 *(p.with_suffix(".lst") for p in paths))}
    generation = systemgen.modpack.pack_image.driver_link_generation(artifacts) if drivers else None
    driver_blobs = {name + ".mod": hashlib.sha256(systemgen.modpack.bound_container(row, generation)).hexdigest()
                    for name, row in drivers.items()}
    rom = plan["rom_load"]
    if rom:
        table = symbols["kos_boot_copies"]
        require([image.get(table + n) for n in range(len(boot_copies(plan)))] == boot_copies(plan),
                "linked reset copy table differs from the declared ROM/SRAM image backing")
    if plan["bootstrap"]:
        symbol = plan["bootstrap"]["symbol"]
        owner, area, _ = definitions[symbol]
        extent = extents[owner, area]
        start = symbols[symbol]
        records = bootstrap_bytes(plan, providers)
        require(extent.role == "const" and extent.contains(start) and
                extent.contains(start + len(records) - 1) and
                bytes(image.get(at, 0) for at in range(start, start + len(records))) == records,
                f"{symbol}: linked boot inputs differ from backed providers")
    return {"format": "kos-kernel-check/1" if pending is None else "kos-kernel-pending/1",
            "profile": plan["profile"],
            "inputs": plan["inputs"], "edges": edges, "writers": writers, "roots": roots,
            "code_data": code_data,
            "providers": providers, "drivers": drivers, "driver_api": driver_api,
            "indirect_open": plan["indirect"],
            "driver_order": list(plan.get("driver_order", ())), "driver_blobs": driver_blobs,
            "driver_generation": generation,
            "boot_zero_zones": [name for name in ("driver_state", "driver_extension", "driver_font", "driver_cache")
                                if name in rom],
            "indirect_sites": indirect, "indirect_candidates": pointers,
            "stack_return_sites": sorted(returns),
            "stack_resume_sites": sorted(stack_resumes),
            "checked_callbacks": callbacks,
            "rom_load": {name: {"slots": plan["zones"][name]["slots"], "pages": pages}
                         for name, pages in rom.items()},
            "reservations": check_reservations(plan, extents, symbols), "contexts": plan["contexts"],
            "areas": {f"{name}:{extent.name}": [extent.start, extent.size, extent.zone, extent.role]
                      for (name, _), extent in extents.items()},
            "artifacts": artifacts}


def inspect_identity(plan, paths, map_path, hex_path, site, kind, *, config=CONFIG,
                     system=None, ioc_phase=False):
    """Show observed object/linked bytes and named relocations without certifying a site.

    The requested identity scope is either one directive or a complete native
    area. The result describes live artifacts; it does not alter declarations.
    """
    plan = validate_plan(plan, config, system=system, ioc_phase=ioc_phase)
    name, section, text = site.split(":")
    offset = int(text, 0)
    modules = read_objects(plan, paths)
    definitions = inspect_objects(plan, modules)
    check_unresolved(plan, modules, definitions)
    areas, symbols = mapcheck.parse_map(map_path.read_text())
    image = ihx.parse_ihx(hex_path.read_text(), top=0x100000)
    extents = contributions(plan, modules, areas)
    symbol_bindings(definitions, extents, symbols)
    check_emitted(modules, extents, image)
    matches = [(area, extent) for (owner, area), extent in extents.items()
               if owner == name and extent.name == section]
    require(len(matches) == 1, f"{site}: unknown or ambiguous linked area")
    area, extent = matches[0]
    module = modules[name]
    data = module.images[area]
    require(offset in data, f"{site}: no emitted byte at the requested site")
    if kind == "directive":
        path = next(p for p in paths if p.stem == name)
        _, directives, _ = instruction_rows(module, path.with_suffix(".lst"), extents)
        size = directives.get((area, offset))
        require(size, f"{site}: no executable-area data directive at this site")
        offsets = range(offset, offset + size)
        identity = code_data_identity(module, area, offset, size)
    else:
        offsets = sorted(data)
        identity = native_identity(module, area)
    relocs = []
    for row in module.relocations:
        if row["source_area"] == area and row["offset"] in offsets:
            symbol, _, address = operand_owner(name, module, row, definitions, extents, symbols)
            relocs.append(dict(row, target=symbol, linked_target=address))
    return {"site": site, "scope": kind, "identity": identity,
            "bytes": [{"offset": at, "object": data[at], "linked": image[extent.address(at)]}
                      for at in offsets],
            "relocations": relocs}


def main(argv=None):
    """Run planning, checked-link or read-only map validation for Make and CI."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("plan", "make", "bootstrap", "bindings", "bindings-c", "boot-copies", "boot-seed",
                                           "link", "check", "inspect"))
    parser.add_argument("input", type=Path)
    parser.add_argument("--profile", default="production")
    parser.add_argument("--system", help="selected driver composition for production profiles")
    parser.add_argument("--ioc-phase", action="store_true", help="check the instrumented IOC timing image")
    parser.add_argument("--config", type=Path, default=CONFIG)
    parser.add_argument("--prefix", default="KERNEL")
    parser.add_argument("--linker", default="sdldz80")
    parser.add_argument("--output", type=Path)
    parser.add_argument("--map", type=Path)
    parser.add_argument("--hex", type=Path)
    parser.add_argument("--objects", nargs="*", type=Path, default=[])
    parser.add_argument("--site", help="object:linked-area:assembler-offset for inspect")
    parser.add_argument("--production-image", action="store_true",
                        help="reject acceptance-only symbols in a production image")
    parser.add_argument("--identity", choices=("native", "directive"), default="native")
    args = parser.parse_args(argv)
    try:
        if args.action in ("plan", "make", "bootstrap", "bindings", "bindings-c", "boot-copies", "boot-seed"):
            result = load_plan(args.input.resolve(), args.profile, system=args.system,
                               ioc_phase=args.ioc_phase)
            if args.action == "bootstrap":
                content = bootstrap_include(result)
            elif args.action in ("bindings", "bindings-c"):
                content = binding_constants(result, c=args.action == "bindings-c")
            elif args.action == "boot-copies":
                content = boot_table_include(boot_copies(result))
            elif args.action == "boot-seed":
                content = boot_table_include(result["contexts"]["system"]["pages"])
            else:
                content = make_plan(result, args.prefix) if args.action == "make" else dump(result)
        else:
            result = json.loads(args.input.read_text(), object_pairs_hook=unique_dict)
            if args.action == "link":
                link(result, args.objects, args.output, args.linker, config=args.config,
                     system=args.system, ioc_phase=args.ioc_phase)
                return 0
            if args.action == "inspect":
                require(args.site and args.map and args.hex and args.output is None,
                        "inspect requires --site, --map and --hex and writes only to stdout")
                content = dump(inspect_identity(result, args.objects, args.map, args.hex,
                                                args.site, args.identity, config=args.config,
                                                system=args.system, ioc_phase=args.ioc_phase))
            else:
                content = dump(verify_link(result, args.objects, args.map, args.hex, config=args.config,
                                           production_image=args.production_image,
                                           system=args.system, ioc_phase=args.ioc_phase))
        if args.output:
            temporary = args.output.with_suffix(args.output.suffix + ".tmp")
            temporary.write_text(content)
            temporary.replace(args.output)
        else:
            print(content, end="")
        return 0
    except (ValueError, OSError, KeyError, IndexError, mapcheck.MapError, systemgen.SystemError,
            subprocess.SubprocessError) as error:
        print(f"kernel placement: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
