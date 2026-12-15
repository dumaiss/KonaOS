"""Seal final links and replay full-provider growth against the production runtime."""
import hashlib
import re
import shutil
import struct
import subprocess
import uuid

from tests.residency_f4a import R1_LIMITS
from tests import residency_p3_c1 as core
from tests import residency_p3_c4 as timing
from tests import residency_p3_c5 as boot
from tests import residency_p3_c6 as service
from tests import system_residency as sr
from tests.replay import STEP_LIMIT, splice_store
from tests.test_production_shell import CARD_PROMPT, ProductionShellReplay
from tools import kernelplace, romfspack

STAGE = "p3-c7"
PAGE = 8192
GROWTH = {
    "nucleus": ("growth-nucleus", "production"),
    "driver": ("growth-driver", "residency-growth"),
    "combined": ("growth-combined", "residency-growth"),
}
SINGLE_IMAGES = {
    "missing-console": ("build-console-serial-fail-selftest", "konaos-console-serial-fail-selftest.bin"),
    "failed-init": ("build-driver-init-fail-selftest", "konaos-driver-init-fail-selftest.bin"),
    "missing-launcher": ("build-boot-missing-selftest", "konaos-boot-missing-selftest.bin"),
    "invalid-launcher": ("build-boot-corrupt-selftest", "konaos-boot-corrupt-selftest.bin"),
    "hello": ("build-helloworld", "konaos-helloworld.bin"),
}
CONFIG_NAME = "growth-residency.json"
LINK_INPUTS = ("konaos.ihx", "konaos.map", "konaos.checked.json", "placement.json", "xmem.lst")
ROMFS = "sys/recovery.romfs"
LIBRARY = "build/sim/libz80core.so"
PUBLIC_ROOT = "build-transitions-test"
PUBLIC_INPUTS = ("transitions_test.bin", "transitions_test.map", "exec/xp_kernel.bin",
                 "exec/xp_kernel.map", "exec/xp_prog.ihx", "exec/xp_prog.map",
                 "exec/proof.json")
CALL_STOP = 0x5F00   # Beginning of the ISR stack, only a host stop marker.
GROWTH_SOURCE = "tests/target/residency/p3_c7_group.asm"
GROUP = "growth_code"
SERVICE_CASES = ("dependency_controls", "partial_endpoint_refusal", "binding_refusals",
                 "bulk_admission", "production_child", "filesystem_verdict")


def owner(output):
    home = output / STAGE
    sr.require(not home.is_symlink() and home.resolve().parent == output,
               "invalid construction output owner")
    return home


def growth_config():
    """Extend the ordinary declaration by one tested nucleus CODE provider."""
    data = sr.read(kernelplace.CONFIG)
    kernel = data["kernel"]
    profile = kernel["profiles"]["production"]
    base = 0xD6000
    profile["zones"][GROUP] = {"banks": ["system"], "range": [base, base + 2 * PAGE],
                               "pages": [0xC4, 0xC5]}
    profile["contexts"][GROUP] = {"bank": "system", "map": {"3": 0xC4, "4": 0xC5}}
    profile["sections"] = profile.get("sections", []) + [["_C7_GROWTH", GROUP, "code", base]]
    profile["rom_load"][GROUP] = [0x3C, 0x3D]
    profile["objects"].append("c7_growth")
    profile["providers"]["growth"] = {"code": "c7_group_call", "code_place": GROUP,
                                      "code_view": 10}
    profile["bootstrap"]["reserve"].append(GROUP)
    profile["roots"].append({"symbol": "c7_group_call", "context": GROUP})
    kernel["objects"]["c7_growth"] = {"source": GROWTH_SOURCE, "place": GROUP,
                                      "sections": ["_C7_GROWTH"]}
    return data


def selected_paths():
    paths = {*service.required_paths(), "build/xmem.lst",
             *(f"{PUBLIC_ROOT}/{name}" for name in PUBLIC_INPUTS)}
    for directory, image in SINGLE_IMAGES.values():
        paths.update(f"{directory}/{part}" for part in (image, *boot.PARTS))
    return sorted(paths)


def copy_inputs(out):
    for name in selected_paths():
        source = sr.ROOT / name
        sr.require(source.is_file(), "missing construction prerequisite " + name)
        target = out / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, target)


def run_build(out, args, name):
    with (out / name).open("w") as log:
        print("cwd:", sr.ROOT, "command:", args, flush=True, file=log)
        subprocess.run(args, cwd=sr.ROOT, stdout=log, stderr=subprocess.STDOUT, check=True)


def build_timing(out):
    """Link the already accepted comparator against the final production ROM."""
    production = out / "build"
    for label in ("kernel", "system"):
        (out / label).mkdir()
    for name in ("konaos.bin", "konaos.map"):
        shutil.copyfile(production / name, out / "kernel" / name)
    shutil.copyfile(production / ROMFS, out / "system/recovery.romfs")
    shutil.copyfile(out / LIBRARY, out / "libz80core.so")
    plan = sr.read(production / "placement.json")
    checked = sr.read(production / "konaos.checked.json")
    areas, symbols = kernelplace.mapcheck.parse_map((production / "konaos.map").read_text())
    probe = out / "probe.rel"
    run_build(out, ["sdasz80", "-plosgff", "-o", str(probe), str(timing.ASM)], "probe-assemble.log")
    external = {name: symbols[name] for name in
                ("_ipc_sr_enter", "_ipc_invoke", "_ipc_invoke_here", "_ipc_sr_leave",
                 "sr_code_enter", "sr_code_leave")}
    code = checked["providers"]["driver_small"]["code"]
    constants = plan["constants"]
    external.update(p3_c4_code_prior=constants["KOS_DAT_SYSTEM"] + 3,
                    p3_c4_code_pages=symbols["sr_views"] + code["view"] * constants["KOS_VIEW_SIZE"] + 7,
                    p3_c4_code_id=code["id"])
    bindings = [arg for name, value in external.items() for arg in ("-g", f"{name}={value:#x}")]
    run_build(out, ["sdldz80", "-n", "-m", "-w", "-i", str(out / "probe.ihx"),
                    "-b", f'_P3_C4_TEST={sum(areas["_COMMON_CONST"]):#x}',
                    "-b", f'_P3_C4_LEAF={sum(areas["_DRIVER_SMALL_CONST"]):#x}',
                    *bindings, str(probe)], "probe-link.log")


def build(output):
    """Build three bounded growth configurations and seal their ordinary link inputs."""
    home = owner(output)
    home.mkdir(exist_ok=True)
    out = home / ("build-" + uuid.uuid4().hex)
    out.mkdir()
    source = sr.identity()
    copy_inputs(out)
    for name in service.FROZEN:
        target = out / "frozen" / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(output / "frozen" / name, target)
    (out / "frozen-images").mkdir()
    for role in service.FROZEN_ROLES:
        image, recovery = service.frozen_image(out, role)
        (out / f"frozen-images/{role}.bin").write_bytes(image)
        (out / f"frozen-images/{role}.romfs").write_bytes(recovery)
    sr.write(out / CONFIG_NAME, growth_config())
    for role, (name, system) in GROWTH.items():
        directory = out / name
        config = kernelplace.CONFIG if role == "driver" else out / CONFIG_NAME
        run_build(out, ["make", "-j1", "KOS_JOBS=1", f"SYSTEM={system}",
                        f"SYSTEM_DIR={directory}", f"BUILD={directory / 'sys'}",
                        f"KERNEL_RESIDENCY={config}", f"RESIDENCY_OBJDIR={directory / 'native'}",
                        f"NUCLEUS_BOOT_OBJDIR={directory / 'nucleus'}", str(directory / "konaos.bin")],
                  name + ".log")
    build_timing(out)
    core.build(out)
    sr.require_identity(source, sr.identity())
    paths = required(out)
    receipt = {"source": source, "tools": core.tool_pins(), "artifacts": [
        {"path": path, "sha256": sr.digest(out / path), "bytes": (out / path).stat().st_size}
        for path in sorted(paths)]}
    sr.write(out / "RECEIPT.json", receipt)
    latest = {"directory": out.name, "receipt": sr.digest(out / "RECEIPT.json")}
    sr.write(home / "LATEST.json", latest)
    return {**latest, "artifacts": len(paths)}


def required(out):
    paths = set(selected_paths())
    paths.update({CONFIG_NAME, "probe.ihx", "probe.map", "probe.rel",
                  "kernel/konaos.map", "kernel/konaos.bin", "system/recovery.romfs",
                  "libz80core.so", "probe-assemble.log", "probe-link.log"})
    for name, _ in GROWTH.values():
        paths.update(f"{name}/{path}" for path in (*LINK_INPUTS, ROMFS, "konaos.bin"))
        paths.add(name + ".log")
    paths.update(f"frozen/{name}" for name in service.FROZEN)
    paths.update(f"frozen-images/{role}.{suffix}" for role in service.FROZEN_ROLES
                 for suffix in ("bin", "romfs"))
    core_select = f"{core.STAGE}/LATEST.json"
    core_build = sr.read(out / core_select)["build"]
    sr.require(core_build.startswith("build-") and "/" not in core_build,
               "invalid linked native core generation")
    paths.update((core_select, f"{core.STAGE}/{core_build}/RECEIPT.json"))
    sr.require(all((out / path).is_file() for path in paths), "missing construction artifact")
    return paths


class ProductionGrowth:
    """Call linked entries on the actual booted map and observe owned pages."""

    def __init__(self, out, directory, *, metadata):
        self.root = out / directory
        self.plan = sr.read(self.root / "placement.json")
        self.link = sr.read(self.root / "konaos.checked.json")
        self.c = self.plan["constants"]
        self.replay = ProductionShellReplay.open(directory, "konaos.bin", root=str(out))
        self.syms = self.replay.syms
        start, _, _, _ = self.link["areas"]["xmem:_MANAGER"]
        listing = (self.root / "xmem.lst").read_text()
        for name in ("_kos_xmem_system_expected", "_system_retirable"):
            pattern = rf"^\s*([0-9A-Fa-f]{{8}})\s+\d+\s+{name}:"
            matches = re.findall(pattern, listing, re.M)
            sr.require(len(matches) == 1, f"missing linked manager observer {name}")
            self.syms[name] = start + int(matches[0], 16)
        self.stream = (self.root / ROMFS).read_bytes()
        if metadata:
            self.extend_directory()
        self.cpu = self.replay.make_cpu(card=True)
        self.at("_kernel_main", "loader")
        self.boot = self.census()
        self.at("_kernel_boot_launcher", "loader")
        self.booted = self.census()
        sr.require(self.booted == self.boot, "driver init changed physical ownership")
        self.scratch = self.syms["_rom_access_staging"]
        self.owner_addr = self.scratch + 32
        self.vector_addr = self.scratch + 34
        self.buffer_addr = self.scratch + 40

    def extend_directory(self):
        """Generate a real ROMFS directory large enough for three metadata sizes."""
        geometry = self.replay.geometry()
        _, files = romfspack.parse_image(self.stream, geometry)
        entries = [(row["name"].encode("ascii"), row["flags"], row["payload"]) for row in files]
        entries.extend((f"meta{index:04d}.bin".encode("ascii"), romfspack.FLAG_DATA,
                        struct.pack("<H", index)) for index in range(600))
        self.stream = romfspack.build_image(entries, geometry)
        _, checked = romfspack.parse_image(self.stream, geometry)
        sr.require(len(checked) == len(entries), "invalid expanded directory")
        self.replay.image = splice_store(self.replay.image, self.stream)

    def physical(self, address, zone):
        window = self.plan["zones"][zone]
        slot, offset = divmod(address & 0xFFFF, PAGE)
        return window["pages"][window["slots"].index(slot)] * PAGE + offset

    def at(self, name, zone):
        z = self.cpu
        address = self.syms[name]
        expected = self.physical(address, zone)
        found = self.replay.drive(
            z, STEP_LIMIT, {address & 0xFFFF},
            lambda _: z.mapper.map_enable and z.mapper.dat_bank == 0 and
            z.mapper.physical(z.pc) == expected or None)
        sr.require(found is not None, f"{name}: missing linked {zone} execution")

    def state(self):
        z = self.cpu
        control = (z.mapper.map_enable << 1) | z.mapper.dat_bank
        mirror = self.replay.nucleus_bytes(z, self.c["KOS_DAT_SYSTEM"], 17)
        hw = bytes([*z.mapper.entries, control])
        sr.require(hw == mirror, "DAT mirror mismatch at call boundary")
        return hw, z.sp, z.iff1, z.iff2

    def census(self):
        rows = service.physical_census(self.replay, self.cpu)
        raw = bytes.fromhex(rows["map"])
        system = self.c["SR_ALLOCATOR_TAG"]
        # No lifecycle allocation is live at this boot-root probe. Unexpected
        # tags must be classified before quoting its system/application split.
        sr.require(all(owner == 0 or owner == system or 1 <= owner <= 7 for owner in raw),
                   "unclassified owner in growth probe")
        sr.require(self.replay.read(self.cpu, "_kos_page_free") == raw.count(0),
                   "allocator counter disagrees with ownership")
        return {"system": [0x80 + i for i, owner in enumerate(raw) if owner == system],
                "application": [0x80 + i for i, owner in enumerate(raw) if 1 <= owner <= 7],
                "total": rows["total"], "free": raw.count(0)}

    def put(self, address, data):
        for index, value in enumerate(data):
            self.cpu.wr(address + index, value)

    def get(self, address, width):
        return bytes(self.cpu.rd(address + index) for index in range(width))

    def call(self, name, *, hl=0, de=0, a=0, zone="nucleus", watch=None, observe=None):
        z = self.cpu
        before = self.state()
        z.a, z.hl, z.de = a, hl, de
        z.pc = self.syms[name] & 0xFFFF
        sr.require(z.mapper.physical(z.pc) == self.physical(self.syms[name], zone),
                   f"{name}: wrong physical entry")
        z.push16(CALL_STOP)
        start = z.tstates
        stop_physical = self.physical(CALL_STOP, "isr_stack")

        def hit(_):
            if z.pc == CALL_STOP:
                return (z.mapper.dat_bank == 0 and
                        z.mapper.physical(z.pc) == stop_physical) or None
            if observe:
                observe()
            return None

        stops = {CALL_STOP, *(watch or ())}
        sr.require(self.replay.drive(z, STEP_LIMIT, stops, hit) is not None,
                   f"{name}: did not return")
        after = self.state()
        sr.require(before[1:] == after[1:], f"{name}: return SP/IFF changed")
        return (z.tstates - start), before[0], after[0]

    def request(self, op, *, owner=None, view=0, expected=0, size=0, preserve=0, source_offset=0,
                append=0, offset=0, length=0, error=0, hook=None,
                at="_kos_xmem_system_expected"):
        header = romfspack.HEADER_SIZE
        pages = list(range(self.c["KOS_ROMFS_FIRST_PAGE"], self.c["KOS_ROMFS_FIRST_PAGE"] + 3))
        self.put(self.vector_addr, bytes(pages))
        owner = self.owner_addr if owner is None else owner
        raw = struct.pack("<BBHHHHHBHHHHHHHH", op, view, owner, expected,
                          size, preserve, self.vector_addr, len(pages), source_offset + header,
                          preserve, append, 0, 0, self.buffer_addr, offset, length)
        sr.require(len(raw) == self.c["SR_REQUEST_SIZE"], "packed manager request width differs")
        self.put(self.scratch, raw)
        publication = self.syms[at] & 0xFFFF
        cycles, before, after = self.call("_kos_xmem_system_invoke", hl=self.scratch,
                                           watch={publication} if hook else None, observe=hook)
        sr.require(self.cpu.de == (-error & 65535) and before == after,
                   f"manager operation {op}: result {self.cpu.de:#x}, expected {-error:#x}, DAT {before.hex()} to {after.hex()}")
        return self.get(self.scratch + 1, 1)[0], cycles

    def binding(self, owner=None):
        owner = self.owner_addr if owner is None else owner
        return int.from_bytes(self.get(owner, 2), "little")

    def entry(self, handle):
        width = self.c["SR_OBJECT_SIZE"]
        base = self.physical(self.syms["_xmem_table"], "metadata")
        at = base + (handle >> 4) * width
        return bytes(self.cpu.phys[at:at + width])

    def scope(self, op, view):
        self.call("sr_dynamic", hl=op << 8 | view)
        sr.require(not self.cpu.f & 1,
                   f"prepared view {view} refused operation {op}")
        return self.cpu.a

    def check_nucleus_growth(self):
        view = self.link["providers"]["growth"]["code"]
        start = self.state()
        row_at = self.syms["sr_views"] + view["view"] * self.c["KOS_VIEW_SIZE"]
        installed = self.get(row_at, self.c["KOS_VIEW_SIZE"])
        sr.require(installed == bytes(view["prepared"]), "linked growth pin was not installed")
        self.cpu.c = view["id"]
        self.cpu.alt_f = 1
        self.call("sr_code_enter", de=int.from_bytes(installed[7:9], "little"))
        sr.require(not self.cpu.f & 1 and self.get(self.syms["sr_code_depth"], 1) == b"\1",
                   "checked static binding could not enter")
        cycles, first, final = self.call("c7_group_call", zone=GROUP)
        sr.require(first == final and self.cpu.de == 0xC701,
                   "extra nucleus near call failed on installed CODE")
        self.cpu.alt_f = 1
        self.call("sr_code_leave", de=int.from_bytes(start[0][3:5], "little"))
        sr.require(self.state() == start, "added nucleus group did not restore its predecessor")
        return {"cycles": cycles, "pages": view["pages"], "view": view["id"]}

    def check_driver_growth(self):
        driver = self.link["drivers"]["c7-probe"]
        endpoint = driver["endpoints"][0]["number"]
        frame = self.scratch + 80
        self.put(frame, bytes([0, 0, 255]) + bytes(29))
        counts = []
        for result in (0x2701, 0x2702):
            _, first, final = self.call("_ipc_nucleus_call", a=endpoint, de=frame)
            sr.require(first == final and self.cpu.de == result and
                       int.from_bytes(self.get(frame + 30, 2), "little") == result,
                       "additional driver did not return retained canonical DATA")
            counts.append(result)
        return {"binding": driver["binding"], "endpoint": endpoint, "counts": counts}

    def refuse_pinned_driver_replacement(self):
        """Exercise actual retirement preflight against canonical driver DATA."""
        z = self.cpu
        z.iff1 = z.iff2 = False
        binding = self.link["providers"]["driver_state"]["data"]
        row = binding["prepared"][4]
        handle = row * 16 + 1
        live = self.entry(handle)
        pages = live[8:8 + live[3]]
        self.put(self.owner_addr, handle.to_bytes(2, "little"))
        before = self.census()
        size = live[6] | live[7] << 8
        view_table = self.syms["sr_views"]
        view_width = self.c["SR_VIEW_MAX"] * self.c["KOS_VIEW_SIZE"]
        pinned = self.get(view_table, self.c["SR_PINNED_MAX"] * self.c["KOS_VIEW_SIZE"])
        endpoint_addr = self.syms["_endpoints"]
        endpoint_width = self.syms["_ipc_call_depth"] - endpoint_addr
        endpoints = self.get(endpoint_addr, endpoint_width)
        page_bytes = [bytes(z.phys[page * PAGE:(page + 1) * PAGE]) for page in pages]
        observations = []

        def observe():
            if z.mapper.physical(z.pc) == self.physical(self.syms["_system_retirable"], "manager"):
                observations.append(self.census())

        self.request(1, expected=handle, size=size, error=4, hook=observe, at="_system_retirable")
        sr.require(observations and all(len(sample["system"]) == len(before["system"]) + len(pages)
                                        for sample in observations), "missing staged driver overlap")
        sr.require(self.binding() == handle and self.entry(handle) == live and self.census() == before and
                   self.get(endpoint_addr, endpoint_width) == endpoints and
                   self.get(view_table, len(pinned)) == pinned and
                   all(bytes(z.phys[p * PAGE:(p + 1) * PAGE]) == data for p, data in zip(pages, page_bytes)),
                   "driver retirement refusal modified a live binding or backing")
        sr.require(not any(self.get(view_table + len(pinned), view_width - len(pinned))[i] & 7
                           for i in range(0, view_width - len(pinned), self.c["KOS_VIEW_SIZE"])),
                   "driver retirement refusal leaked a provisional descriptor")
        self.put(self.owner_addr, bytes(2))
        staged = observations[0]["system"]
        return {"handle": handle, "bytes": size, "old_pages": list(pages),
                "provisional_pages": sorted(set(staged) - set(before["system"])),
                "staged_system_pages": staged, "reclaimed": before, "errno": 4,
                "endpoint_state_sha256": hashlib.sha256(endpoints).hexdigest(),
                "installed_pins_sha256": hashlib.sha256(pinned).hexdigest()}

    def measure_metadata(self):
        """Exercise real ROMFS directory growth, reads, conflicts and reclamation."""
        self.put(self.owner_addr, b"\0\0")
        previous, old = 0, 0
        original = self.census()
        rows = []
        for size in (4096, 12288, 20480):
            peak = []
            def observe():
                if self.cpu.mapper.physical(self.cpu.pc) == self.physical(
                        self.syms["_kos_xmem_system_expected"], "manager"):
                    peak.append(self.census())

            view, cycles = self.request(1, expected=old, size=size, preserve=previous,
                                        source_offset=previous, append=size - previous, hook=observe)
            current = self.binding()
            after = self.census()
            new = self.entry(current)
            pages = new[8:8 + new[3]]
            sr.require(len(peak) == 1 and current != old and new[0] and
                       (not old or not self.entry(old)[0]), "owner publication/retirement mismatch")
            sr.require(len(peak[0]["system"]) == len(original["system"]) +
                       ((previous + PAGE - 1) // PAGE) + ((size + PAGE - 1) // PAGE),
                       "incomplete old-plus-new census")
            start = romfspack.HEADER_SIZE
            expected = self.stream[start:start + size]
            actual = b"".join(bytes(self.cpu.phys[page * PAGE:(page + 1) * PAGE]) for page in pages)[:size]
            sr.require(actual == expected and set(pages) <= set(after["system"]),
                       "replacement directory bytes or ownership differ")
            # Read complete on-disk directory entries near each page boundary.
            width = romfspack.ENTRY_SIZE
            read_offsets = sorted({0, ((size - width) // width) * width,
                                   *[boundary // width * width for boundary in range(PAGE, size, PAGE)]})
            for offset in read_offsets:
                self.request(2, expected=current, offset=offset, length=width)
                sr.require(self.get(self.buffer_addr, width) == expected[offset:offset+width],
                           "manager consumer read differs from ROMFS entry")
            if old:
                self.request(2, expected=old, length=1, error=2)
            if size == 4096:
                self.scope(1, view)
                prior = self.census(), self.entry(current), self.binding()
                self.request(1, expected=current, size=12288, preserve=size, source_offset=size,
                             append=12288 - size, error=4)
                sr.require(prior == (self.census(), self.entry(current), self.binding()),
                           "open-view refusal changed owner, row or physical backing")
                self.scope(2, view)
                self.request(1, expected=current, size=12288, preserve=size, source_offset=size,
                             append=12288 - size, error=2,
                             hook=lambda: self.put(self.owner_addr, b"\x77\x07"))
                sr.require(self.binding() == 0x777 and prior[:2] == (self.census(), self.entry(current)),
                           "late owner recheck did not roll back staging")
                self.put(self.owner_addr, current.to_bytes(2, "little"))
            rows.append({"bytes": size, "cycles": cycles, "generation_handle": current,
                         "metadata_pages": list(pages), "peak": peak[0], "after": after,
                         "data_sha256": hashlib.sha256(actual).hexdigest()})
            previous, old = size, current
        self.request(5, expected=old)
        sr.require(self.binding() == 0 and not self.entry(old)[0] and self.census() == original,
                   "directory retirement leaked system pages")
        return {"steps": rows, "reclaimed": original, "open_view_refused": True,
                "late_publication_rollback": True}


    def exhaust_metadata_rows(self):
        """Fill real runtime rows, verify the extra request refuses, and reuse a slot."""
        original = self.census()
        owners = [self.owner_addr, self.scratch + 120, self.scratch + 122]
        capacity = self.c["SR_MUTABLE_OBJECTS"]
        sr.require(capacity + 1 == len(owners), "capacity fixture needs one more owner than the pool")
        handles = []
        for owner in owners:
            self.put(owner, bytes(2))
        for owner in owners[:capacity]:
            self.request(1, owner=owner, size=4096, append=4096)
            handles.append(self.binding(owner))
        full = self.census()
        entries = [self.entry(handle) for handle in handles]
        pinned = self.syms["sr_views"]
        view_size = self.c["SR_VIEW_MAX"] * self.c["KOS_VIEW_SIZE"]
        live_views = self.get(pinned, view_size)
        sr.require(len(set(handles)) == capacity and
                   len(full["system"]) == len(original["system"]) + capacity,
                   "manager runtime rows did not exhaust")
        self.request(1, owner=owners[-1], size=4096, append=4096, error=6)
        sr.require(self.binding(owners[-1]) == 0 and self.census() == full and
                   entries == [self.entry(handle) for handle in handles] and
                   self.get(pinned, view_size) == live_views,
                   "runtime row exhaustion changed a live owner, record or physical backing")
        self.request(5, owner=owners[0], expected=handles[0])
        self.request(1, owner=owners[-1], size=4096, append=4096)
        replacement = self.binding(owners[-1])
        sr.require(replacement >> 4 == handles[0] >> 4 and replacement != handles[0],
                   "retired runtime slot did not acquire a fresh generation")
        self.request(2, expected=handles[0], length=1, error=2)
        self.request(5, owner=owners[1], expected=handles[1])
        self.request(5, owner=owners[-1], expected=replacement)
        sr.require(not any(self.binding(owner) for owner in owners) and self.census() == original,
                   "runtime capacity probe leaked an owner or allocation")
        return {"capacity": capacity, "handles": handles, "new_generation": replacement,
                "full": full, "reclaimed": original, "errno": 6}



def verify_growth(out):
    results = {}
    selections = {"base": ("build", "production"), **GROWTH}
    for role, (directory, system) in selections.items():
        config = out / CONFIG_NAME if role in ("nucleus", "combined") else kernelplace.CONFIG
        base = out / directory
        plan = sr.read(base / "placement.json")
        kernelplace.validate_plan(plan, config, system=system)
        sr.require(boot.pack(base, sr.read(base / "konaos.checked.json"))[0] ==
                   (base / "konaos.bin").read_bytes(), "growth ROM differs from its checked link")
        same = ProductionGrowth(out, directory, metadata=role in ("base", "combined"))
        result = {"boot": same.boot, "after_init": same.booted, "resources": boot.linked_resources(base)}
        if role in ("nucleus", "combined"):
            result["nucleus"] = same.check_nucleus_growth()
        if role in ("driver", "combined"):
            result["driver"] = same.check_driver_growth()
        if role in ("base", "combined"):
            result["metadata"] = same.measure_metadata()
            result["driver_replacement_refusal"] = same.refuse_pinned_driver_replacement()
        if role == "combined":
            result["capacity_refusal"] = same.exhaust_metadata_rows()
        peaks = [len(same.boot["system"]), len(same.booted["system"])]
        peaks.extend(len(row["peak"]["system"]) for row in result.get("metadata", {}).get("steps", []))
        if "driver_replacement_refusal" in result:
            peaks.append(len(result["driver_replacement_refusal"]["staged_system_pages"]))
        if "capacity_refusal" in result:
            peaks.append(len(result["capacity_refusal"]["full"]["system"]))
        peak = max(peaks)
        sr.require(peak <= 32, f"{role}: peak system page budget exceeded")
        result["system_peak"] = peak
        results[role] = result
    return results


def reboot_routes(out):
    """Trace SYS_REBOOT through actual namespace lookup and IOC dispatch."""
    replay = ProductionShellReplay.open("build", "konaos.bin", root=str(out))
    plan = sr.read(out / "build/placement.json")
    entry = replay.syms["_vfs_ns_publication_endpoint"] & 65535
    pages = plan["zones"]["vfs"]["pages"]
    slot, offset = divmod(entry, PAGE)
    physical = pages[slot - 3] * PAGE + offset
    results = {}
    for case, errno in (("active-reset", None), ("returning-reset", 0x0A), ("absent-ioc", 0x03)):
        z = replay.make_cpu(card=True)
        replay.run_to(z, CARD_PROMPT)
        replay.idle(z)
        before = service.physical_census(replay, z)
        working = tuple(z.mapper.entries[8:])
        caller_pc = 0x1C00
        z.wr(caller_pc, 0xF7)
        z.pc, z.a, z.hl = caller_pc, 0x0C, 0
        stack = z.sp
        z.halted = False
        seen = []
        if case == "returning-reset":
            z.hid._host_reset = lambda: None

        def watch(_):
            if z.pc == entry and z.mapper.dat_bank == 0 and z.mapper.physical(entry) == physical:
                seen.append(z.tstates)
                if case == "absent-ioc":
                    # Simulate an empty namespace for this lookup after boot.
                    address = replay.syms["_vfs_ns_pub_count"] & 65535
                    saved = z.rd(address)
                    z.wr(address, 0)
                    seen.append(saved)
                return None
            return (z.pc == 0 and z.mapper.map_enable == 0 or
                    z.pc == caller_pc + 1 and z.mapper.dat_bank == 1) or None

        stopped = replay.drive(z, STEP_LIMIT, {0, entry, caller_pc + 1}, watch)
        sr.require(stopped is not None and len(seen) == (2 if case == "absent-ioc" else 1),
                   f"{case}: missing mapped namespace lookup/return")
        if case == "absent-ioc":
            address = replay.syms["_vfs_ns_pub_count"] & 65535
            count_slot, count_offset = divmod(address, PAGE)
            z.phys[pages[count_slot - 3] * PAGE + count_offset] = seen[1]
        resets = sum(row[0] == z.hid.CMD_RESET for row in z.hid.requests)
        if case == "active-reset":
            sr.require(z.pc == 0 and z.hid.host_resets == 1 and resets == 1,
                       "IOC did not restore the reset pass map")
        else:
            expected = 1 if case == "returning-reset" else 0
            sr.require(z.f & 1 and z.a == errno and resets == expected and not z.hid.host_resets,
                       f"{case}: expected errno {errno}, got {z.a} with flags {z.f}")
            sr.require(z.sp == stack and tuple(z.mapper.entries[8:]) == working and
                       service.physical_census(replay, z) == before,
                       f"{case}: returning IOC changed the caller's ownership or context")
        results[case] = {"site": entry, "physical": physical, "lookup_cycles": seen[0],
                         "status": errno, "controller_requests": resets}
    return results


def public_r1(out):
    """Verify timing from the freshly built public transition fixture."""
    proof = sr.read(out / PUBLIC_ROOT / "exec/proof.json")
    rows = proof["r1"]
    sr.require_cases(list(rows), set(R1_LIMITS))
    for name, (cycle_limit, masked_limit) in R1_LIMITS.items():
        row = rows[name]
        cycles, masked = row["t"], row["masked_t"]
        sr.require((row["limit_t"], row["limit_masked_t"]) == (cycle_limit, masked_limit)
                   and row["ok"] and 0 <= masked <= cycles <= cycle_limit
                   and (masked_limit is None or masked <= masked_limit),
                   f"public timing limit failed: {name}")
    return rows


def verify(output):
    """Authenticate the complete selected generation and replay without building."""
    home = owner(output)
    latest = sr.read(home / "LATEST.json")
    out = home / latest["directory"]
    sr.require(not out.is_symlink() and out.parent == home and out.name.startswith("build-"),
               "invalid selected construction output")
    receipt_path = out / "RECEIPT.json"
    sr.require(not receipt_path.is_symlink() and sr.digest(receipt_path) == latest["receipt"],
               "construction receipt differs")
    receipt = sr.read(receipt_path)
    sr.require_identity(receipt["source"], sr.identity())
    sr.require(receipt["tools"] == core.tool_pins(), "construction toolchain changed")
    sr.require_cases([row["path"] for row in receipt["artifacts"]], required(out))
    for row in receipt["artifacts"]:
        sr.checked_file(out, row)
    sr.require(sr.digest(out / LIBRARY) == sr.digest(sr.ROOT / LIBRARY),
               "simulator differs from sealed corrected clock")
    sr.require(sr.read(out / CONFIG_NAME) == growth_config(), "growth declaration differs")

    images = service.checked_images(out)
    for role, (directory, image) in SINGLE_IMAGES.items():
        base = out / directory
        report = sr.read(base / "konaos.checked.json")
        payload, facts = boot.pack(base, report, missing=role == "missing-console")
        sr.require(payload == (base / image).read_bytes(), f"{role}: packing differs")
        images[role] = {"sha256": sr.digest(base / image), "rom": facts}

    plan = sr.read(out / "build/placement.json")
    report = sr.read(out / "build/konaos.checked.json")
    paths = timing.replay(out, plan, report)
    timing.require_combined_ceiling(paths)
    sr.require_cases(list(paths), set(sr.read(timing.SPEC)["cases"]) - {"linked-admission"})
    results = {name: getattr(service, name)(out) for name in SERVICE_CASES}
    results["serial"] = boot.BootTrace(out, service.IMAGES["serial"][0]).run()
    results["reboot"] = reboot_routes(out)
    results["frozen"] = service.frozen_records(out)
    results["boot_refusals"] = {
        "corrupt-store": boot.failure(out, boot.TestSerialVariant,
                                     "test_corrupt_recovery_header_stops_before_driver_loading"),
        "missing-driver": boot.failure(out, boot.TestRequiredConsoleFailure,
                                      "test_boot_fails_explicitly_on_the_missing_console"),
        "failed-init": boot.failure(out, boot.TestRequiredConsoleInitFailure,
                                   "test_boot_fails_on_the_refusing_driver"),
    }
    results["configuration_controls"] = boot.pack_controls(out, sr.read(boot.SPEC))
    for role, marker, earlier in (("namespace", "ns selftest: OK\r\n", ()),
                                  ("ipc", "ipccopy: PASS\r\n", ("ipc: PASS\r\n",)),
                                  ("xmem", "xmem-selftest: PASS\r\n", ())):
        results[role] = service.serial_verdict(out, role, marker, earlier=earlier,
                                              limit=service.POOL_STEP_LIMIT)
    return {"receipt": latest["receipt"], "images": images, "growth": verify_growth(out),
            "timing": paths, "public_r1": public_r1(out),
            "service_cases": results, "core": core.verify(out), "rebuilt": False}
