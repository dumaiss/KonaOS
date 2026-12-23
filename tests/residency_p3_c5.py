"""Seal ordinary C5 image artifacts and replay reset without modifying them."""
from pathlib import Path
import shutil
import uuid

from tests import system_residency as sr
from tests.test_console_serial import (
    DRIVERS_READY, DRIVER_SET, PROMPT, SHELL_EXIT, SHELL_PROMPT,
    SERIAL_IRQ_LINE, TestRequiredConsoleFailure, TestRequiredConsoleInitFailure,
    TestSerialVariant,
)
from tests.z80sim import read_symbols
from tools import kernelplace, pack_image, romfspack

STAGE = "p3-c5"
SPEC = sr.ROOT / "tests/target/residency/p3_c5.json"
MEMORY = sr.ROOT / "platform/zephyr80/private/memory.inc"
PARTS = ("konaos.checked.json", "konaos.ihx", "konaos.map", "placement.json",
         "sys/recovery.romfs", "sys/modules/drivers.man", "sys/store.json")
APPS = ("shell", "monitor")


def owner(output):
    home = output / STAGE
    sr.require(not home.is_symlink() and home.resolve().parent == output,
               "invalid C5 output owner")
    return home


def build(output):
    """Capture all named ROMs and checked inputs built by normal Make targets."""
    home = owner(output)
    home.mkdir(exist_ok=True)
    out = home / ("build-" + uuid.uuid4().hex)
    out.mkdir()
    source = sr.identity()
    spec = sr.read(SPEC)
    paths = ["build/sim/libz80core.so"]
    for role, (directory, image) in ((r, v) for r, v in spec.items() if r != "purposes"):
        paths.extend(f"{directory}/{part}" for part in (image, *PARTS))
        if role == "serial":
            paths.extend(f"{directory}/sys/user/{app}/{app}.map" for app in APPS)
            paths.extend(f"{directory}/sys/modules/{app}.exe" for app in APPS)
    for name in paths:
        source_path = sr.ROOT / name
        sr.require(source_path.is_file(), "build required image artifact first: " + name)
        target = out / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source_path, target)
    sr.require_identity(source, sr.identity())
    receipt = {"source": source, "spec": spec, "artifacts": sr.artifact_rows(out)}
    sr.write(out / "RECEIPT.json", receipt)
    sr.write(home / "LATEST.json", {"directory": out.name,
                                  "receipt": sr.digest(out / "RECEIPT.json")})
    return {"directory": str(out), "receipt": sr.digest(out / "RECEIPT.json"),
            "artifacts": len(receipt["artifacts"])}


def pack_controls(out, spec):
    """Replicate checked packing byte-for-byte and prove fault-only admission."""
    inputs = {}
    for role, (directory, image) in ((r, v) for r, v in spec.items() if r != "purposes"):
        build_dir = out / directory
        link = sr.read(build_dir / "konaos.checked.json")
        plan = sr.read(build_dir / "placement.json")
        sr.require(link["inputs"] == plan["inputs"], "checked and planned inputs differ")
        sr.require(plan == kernelplace.load_plan(kernelplace.CONFIG, "production",
                                               system=plan["system"]),
                   "placed system differs from the current declarations")
        inputs[role] = (build_dir, image, link)
        payload, facts = pack(build_dir, link, missing=role == "missing")
        sr.require(payload == (build_dir / image).read_bytes(), "packed bytes changed for " + role)
        inputs[role] += (facts,)
    directory, _, link, _ = inputs["missing"]
    refuse(lambda: pack(directory, link), "bindings do not match")
    production_dir, _, production, _ = inputs["production"]
    refuse(lambda: pack(production_dir, production, missing=True), "checked console-serial-missing")
    refuse(lambda: pack(directory, {**link, "format": "kos-kernel-pending/1"}, missing=True),
           "complete checked placement")
    geometry = romfspack.load_geometry(MEMORY)
    _, records = romfspack.parse_image((directory / "sys/recovery.romfs").read_bytes(), geometry)
    wrong_omit = [(row["name"].encode("ascii"), row["flags"], row["payload"])
                  for row in records if row["name"] != "ioc.mod"]
    refuse(lambda: pack(directory, link, missing=True,
                        recovery=romfspack.build_image(wrong_omit, geometry)),
           "bindings do not match")
    stale = [(row["name"].encode("ascii"), row["flags"], row["payload"] if row["name"] != "ioc.mod"
              else row["payload"][:-1] + bytes([row["payload"][-1] ^ 1]))
             for row in records]
    refuse(lambda: pack(directory, link, missing=True,
                        recovery=romfspack.build_image(stale, geometry)),
           "recovery driver generation differs")
    return {role: {"sha256": sr.digest(directory / image), "layout": facts,
                   "intentional_boot_refusal_fixture": role in ("missing", "init")}
            for role, (directory, image, _, facts) in inputs.items()}


def pack(directory, link, *, missing=False, recovery=None):
    if recovery is None:
        recovery = (directory / "sys/recovery.romfs").read_bytes()
    return pack_image.pack((directory / "konaos.ihx").read_text(),
                           (directory / "konaos.map").read_text(), recovery, MEMORY,
                           placement=link, test_omit_sio=missing)


def refuse(fn, expected):
    try:
        fn()
    except pack_image.LayoutError as error:
        sr.require(expected in str(error), str(error))
    else:
        raise ValueError("packer accepted an invalid image: " + expected)


def linked_resources(directory):
    """Measure occupied fixed span, packed common, stacks and reserved SRAM contributors."""
    link = sr.read(directory / "konaos.checked.json")
    plan = sr.read(directory / "placement.json")
    first, ceiling = plan["zones"]["nucleus"]["range"]
    fixed = [(start, size) for start, size, zone, _ in link["areas"].values()
             if zone == "nucleus" and size]
    occupied = max(start + size for start, size in fixed) - first
    payload = sum(size for _, size in fixed)
    common_packed = link["reservations"]["common_packed"]
    sr.require(occupied <= ceiling - first, "integrated fixed span exceeds ceiling")
    sr.require(plan["constants"]["KOS_COMMON_CEILING"] - common_packed >= 256,
               "integrated packed common reserve below 256 B")
    reservations = {}
    for name in plan["bootstrap"]["reserve"]:
        zone = plan["zones"][name]
        for index, page in enumerate(zone["pages"]):
            start = zone["range"][0] // plan["page"] * plan["page"] + index * plan["page"]
            end = start + plan["page"]
            parts = {part: min(base + size, end) - max(base, start)
                     for part, (base, size, area, _) in link["areas"].items()
                     if area == name and size and max(base, start) < min(base + size, end)}
            reservations.setdefault(page, {}).update({name: parts})
    symbols = read_symbols(directory / "konaos.map")
    stacks = dict(link["reservations"]["stacks"],
                  gate=[symbols["kos_gate_stack"], symbols["kos_gate_stack_top"]])
    return {"occupied": occupied, "payload": payload, "padding": occupied - payload,
            "fixed_free": ceiling - first - occupied, "common_packed": common_packed,
            "common_free": plan["constants"]["KOS_COMMON_CEILING"] - common_packed,
            "reserved_pages": reservations, "stacks": stacks}


class BootTrace:
    """Observe actual reset, driver and process phases in the packed serial image."""

    def __init__(self, out, directory):
        self.replay = TestSerialVariant()
        self.replay.root = str(out)
        self.replay.setUp()
        self.plan = sr.read(out / directory / "placement.json")
        self.constants = self.plan["constants"]
        self.z = self.replay.start()
        self.phases = {}
        self.programs = {name: (out / directory / "sys/modules" / (name + ".exe")).read_bytes()
                         for name in APPS}
        self.applinks = {name: read_symbols(out / directory / "sys/user" / name / (name + ".map"))
                         for name in APPS}

    def fixed(self, symbol, count=1):
        return self.replay.nucleus_bytes(self.z, self.replay.syms[symbol], count)

    def at(self, label, symbol, zone, *, expected_ready=None):
        """Stop on the exact linked CODE backing in the system context."""
        z = self.z
        address = self.replay.syms[symbol] if isinstance(symbol, str) else symbol
        pc = address & 0xFFFF
        slot, offset = divmod(pc, self.plan["page"])
        backing = self.plan["zones"][zone]
        physical = backing["pages"][backing["slots"].index(slot)] * self.plan["page"] + offset

        def right_code(_):
            if z.mapper.map_enable and z.mapper.dat_bank == 0 and z.mapper.physical(pc) == physical:
                return True
            return None

        sr.require(self.replay.drive(z, 5_000_000, {pc}, right_code) is not None,
                   "missing boot phase " + label)
        self.sample(label)
        if expected_ready is not None:
            sr.require(self.fixed("sr_system_ready")[0] == expected_ready, "readiness order: " + label)

    def sample(self, label, check_allocator=True):
        """Read actual DAT, allocator, stacks and activation bytes at a stop."""
        z = self.z
        row = {"pc": z.pc, "sp": z.sp, "cycles": z.tstates, "iff1": z.iff1,
               "bank": z.mapper.dat_bank, "mapped": z.mapper.map_enable,
               "physical_pc": z.mapper.physical(z.pc), "entries": list(z.mapper.entries)}
        if check_allocator:
            first = self.constants["KOS_DAT_SRAM_FIRST"]
            size = self.constants["KOS_DAT_SRAM_PAGES"]
            raw = self.fixed("_kos_page_owner", size)
            free = self.fixed("_kos_page_free")[0]
            sr.require(free == raw.count(0), "allocator count diverged at " + label)
            row.update(free=free, pages={owner: [first + index for index, value in enumerate(raw)
                                               if value == owner]
                                        for owner in sorted(set(raw) - {0})})
            mirror = self.constants["KOS_DAT_SYSTEM"]
            at = self.replay.nucleus_address(mirror)
            sr.require(list(z.phys[at:at + 16]) == row["entries"], "DAT mirror mismatch at " + label)
            row.update(views=list(self.fixed("sr_runtime_state", 7)),
                       homes=list(self.fixed("sr_home", 4)),
                       process=self.fixed("_process_running_pid")[0])
        self.phases[label] = row
        return row

    def in_process(self, pid, owner):
        z = self.z
        if (z.mapper.dat_bank == 1 and self.fixed("_process_running_pid")[0] == pid and
                z.mapper.physical(z.pc) // self.plan["page"] in owner):
            return True
        return None

    def wait_exit(self, label):
        """Observe the working map after an actual SDK input-wait HALT wakes."""
        z = self.z
        pc = self.applinks["shell"]["_kos_idle_halt"]
        first = self.constants["KOS_DAT_SRAM_FIRST"]
        count = self.constants["KOS_DAT_SRAM_PAGES"]
        owner = [first + index for index, tag in enumerate(self.fixed("_kos_page_owner", count))
                 if tag == 1]
        sr.require(owner, "shell owns no physical backing: " + label)

        exe = self.programs["shell"]
        offset = int.from_bytes(exe[24:28], "little") + pc - 0x100
        code = exe[offset:offset + 12]
        sr.require(len(code) == 12, "truncated shell wait")
        serial = self.replay.checked_link["drivers"]["sio"]["binding"] & 0xff
        zone, = [name for name, binding in self.replay.checked_link["providers"].items()
                 if binding.get("code", {}).get("id") == serial]
        pages = self.plan["zones"][zone]["pages"]
        homes = self.plan["contexts"]["system"]["pages"][3:5]

        def in_app(_):
            if (self.in_process(0, owner) and
                    bytes(z.rd(pc + i) for i in range(12)) == code):
                return True

        def settled(phase):
            # The outer IPC call can leave its last provider mapped in
            # unowned system CODE slots. The home pair itself must not
            # change, and no prepared CODE or DATA view may remain live.
            row = self.sample(label + phase)
            sr.require(row["views"] == [0] * 7 and row["homes"][:2] == homes
                       and row["entries"][3:5] == pages,
                       "unexpected serial wait mapping: " + label + phase)
            return row

        # A serial prompt can be observed between a mirror store and its OUT.
        # Check the settled mapping at the owned SDK input entry instead.
        sr.require(self.replay.drive(z, 3_000_000, {pc}, in_app) is not None,
                   "SDK input wait was not entered: " + label)
        entry = settled("-input-entry")
        resume = z.rd16(z.sp)
        for _ in range(200_000):
            z.step()
            if z.halted and z.mapper.dat_bank == 1:
                break
        else:
            raise ValueError("SDK input wait did not halt: " + label)
        settled("-halt")
        sr.require(self.replay.drive(z, 3_000_000, {resume}, in_app) is not None,
                   "SDK input wait did not wake: " + label)
        row = settled("-wake")
        sr.require(not z.halted and row["entries"][8:] == entry["entries"][8:],
                   "working map changed through wait: " + label)

    def monitor_poll(self):
        """The monitor polls both input routes, using its own process backing."""
        owner = self.sample("monitor-prompt")["pages"][2]
        pc = self.applinks["monitor"]["_key_pending"]
        z = self.z
        exe = self.programs["monitor"]
        offset = int.from_bytes(exe[24:28], "little") + pc - 0x100
        expected = exe[offset:offset + 12]

        def polling(_):
            if (self.in_process(1, owner) and len(expected) == 12 and
                    bytes(z.rd(pc + i) for i in range(12)) == expected):
                return True

        sr.require(self.replay.drive(z, 3_000_000, {pc}, polling) is not None,
                   "monitor is not polling in the child process")
        self.sample("monitor-input-poll")

    def check_boot_ownership(self):
        """Check linked pins, object records and the exact allocator reserve list."""
        constants, replay = self.constants, self.replay
        boot = kernelplace.bootstrap_bytes(self.plan, replay.checked_link["providers"])
        views_end = 2 + constants["SR_PINNED_MAX"] * constants["KOS_VIEW_SIZE"]
        objects_len = constants["SR_BOOT_OBJECTS"] * constants["SR_OBJECT_SIZE"]
        objects_end = views_end + objects_len
        sr.require(self.fixed("sr_views", views_end - 2) == boot[2:views_end],
                   "published pinned views differ from checked boot inputs")
        at = ((self.plan["zones"]["metadata"]["pages"][0] << 13) |
              (replay.syms["_xmem_table"] & 0x1FFF))
        at += constants["SR_APPLICATION_OBJECTS"] * constants["SR_OBJECT_SIZE"]
        actual = bytes(self.z.phys[at:at + objects_len])
        sr.require(actual == boot[views_end:objects_end],
                   "boot object table differs from checked boot inputs")
        reserved = self.phases["crt-kernel-entry"]["pages"]
        sr.require(reserved == {constants["SR_ALLOCATOR_TAG"]: list(boot[objects_end:-1])},
                   "allocator does not own exactly the linked reserve list")
        self.phases["crt-kernel-entry"]["pinned_views"] = self.fixed("sr_views", views_end - 2).hex()
        self.phases["crt-kernel-entry"]["system_objects"] = actual.hex()

    def run(self):
        r, z = self.replay, self.z
        reset = self.sample("reset", check_allocator=False)
        sr.require(not reset["mapped"] and reset["physical_pc"] == 0, "reset is not pass-mode ROM")
        self.at("owned-but-unpublished", "sr_system_publish_ready", "boot", expected_ready=0)
        self.at("crt-kernel-entry", "_kernel_main", "loader", expected_ready=1)
        self.check_boot_ownership()
        self.at("irq-setup", "_irq_init", "loader", expected_ready=1)
        self.at("before-driver-policy", "_kernel_boot_drivers", "loader", expected_ready=1)
        self.at("loader-entry", "_driver_load_all", "loader", expected_ready=1)
        sr.require(not self.phases["crt-kernel-entry"]["iff1"] and self.phases["loader-entry"]["iff1"],
                   "IRQ enable order changed")
        sr.require(self.phases["crt-kernel-entry"]["entries"] == self.plan["contexts"]["system"]["pages"],
                   "CRT DAT differs from checked home mapping")
        for name in r.checked_link["driver_order"]:
            driver = r.checked_link["drivers"][name]
            zone, = [key for key, binding in r.checked_link["providers"].items()
                     if binding.get("code", {}).get("id") == driver["binding"] & 0xFF]
            for phase in ("boot", "init"):
                if driver[phase] != 0xFFFF:
                    self.at(name + "-" + phase, driver[phase], zone, expected_ready=1)
        self.at("launcher", "_kernel_boot_launcher", "loader", expected_ready=1)
        r.run_until(z, [SHELL_PROMPT], limit=5_000_000)
        r.assert_driver_set(z, DRIVER_SET, DRIVER_SET)
        sr.require(DRIVERS_READY in bytes(z.sio_tx), "drivers did not start")
        self.wait_exit("shell")
        for command, expected in ((b"pwd\r", b"/\r\n"),
                                  (b"/system/absent.exe\r", b"not found"),
                                  (b"/system/known.bin\r", b"invalid argument")):
            start = len(z.sio_tx)
            z.sio_rx.extend(command)
            r.run_until(z, [SHELL_PROMPT], since=start, limit=5_000_000)
            sr.require(expected in bytes(z.sio_tx[start:]), "wrong result for " + repr(command))
        self.wait_exit("shell-after-refusals")
        sr.require(self.phases["shell-wake"]["pages"] ==
                   self.phases["shell-after-refusals-wake"]["pages"],
                   "an unsuccessful child preparation leaked pages")
        start = len(z.sio_tx)
        z.sio_rx.extend(b"monitor\r")
        self.at("child-preflight", "_kos_process_continuation_size", "common")
        self.at("child-preflight-result", z.rd16(z.sp), "nucleus")
        size = z.de
        self.phases["child-preflight-result"]["bytes"] = size
        sr.require(size <= 32, "child continuation exceeded its 32 B preflight limit")
        self.at("child-copy-entry", "_kos_process_launch", "common")
        size = r.syms["kos_gate_stack_top"] - z.sp
        self.phases["child-copy-entry"]["bytes"] = size
        sr.require(0 < size <= 48, "child continuation exceeded its 48 B save slot")
        r.run_until(z, [PROMPT], since=start, limit=5_000_000)
        self.monitor_poll()
        r.type_serial(z, b"r\r", SERIAL_IRQ_LINE)
        r.type_serial(z, b"q\r", SHELL_PROMPT.encode())
        self.wait_exit("restored-shell")
        sr.require(self.phases["shell-wake"]["pages"] ==
                   self.phases["restored-shell-wake"]["pages"],
                   "child pages did not return while restoring the shell")
        sr.require(self.phases["shell-wake"]["entries"][8:] ==
                   self.phases["restored-shell-wake"]["entries"][8:],
                   "parent working mapping was not restored")
        r.type_serial(z, b"exit\r", SHELL_EXIT)
        r.run_until(z, [SHELL_PROMPT], since=bytes(z.sio_tx).index(SHELL_EXIT), limit=5_000_000)
        self.wait_exit("relaunched-shell")
        return {"phases": self.phases, "serial": r.transcript(z)}


def failure(out, test_type, method):
    """Retain the transcript from the maintained mapped refusal case."""
    test = test_type()
    test.root = str(out)
    test.setUp()
    boot = test.start
    def capture():
        test.cpu = boot()
        return test.cpu
    test.start = capture
    getattr(test, method)()
    return {"pc": test.cpu.pc, "sp": test.cpu.sp, "serial": test.transcript(test.cpu)}


def verify(output):
    """Read the sealed build, verify identities and replay without artifact writes."""
    home = owner(output)
    latest = sr.read(home / "LATEST.json")
    out = (home / latest["directory"]).resolve()
    sr.require(out.parent == home and sr.digest(out / "RECEIPT.json") == latest["receipt"],
               "C5 receipt differs from selected build")
    receipt = sr.read(out / "RECEIPT.json")
    sr.require_identity(receipt["source"], sr.identity())
    sr.require(receipt["spec"] == sr.read(SPEC), "C5 purpose catalogue changed")
    for row in receipt["artifacts"]:
        sr.checked_file(out, row)
    sr.require(sr.digest(sr.ROOT / "build/sim/libz80core.so") ==
               sr.digest(out / "build/sim/libz80core.so"), "live simulator differs from sealed core")
    spec = receipt["spec"]
    images = pack_controls(out, spec)
    result = BootTrace(out, spec["serial"][0]).run()
    result["refusals"] = {
        "corrupt_recovery": failure(out, TestSerialVariant,
                                    "test_corrupt_recovery_header_stops_before_driver_loading"),
        "missing_driver": failure(out, TestRequiredConsoleFailure,
                                  "test_boot_fails_explicitly_on_the_missing_sio"),
        "failed_init": failure(out, TestRequiredConsoleInitFailure,
                               "test_boot_fails_on_the_refusing_driver"),
    }
    result.update(images=images, receipt=latest["receipt"])
    result["packer_refusals"] = ["ordinary missing record", "wrong system",
                                 "pending link", "additional omission", "stale member"]
    result["linked_resources"] = {role: linked_resources(out / spec[role][0])
                                  for role in ("serial", "production")}
    return result
