"""Seal checked service images and exercise their selected providers from reset."""

from collections import Counter
from copy import deepcopy
import shutil
import struct
import uuid

from tests import system_residency as sr
from tests.replay import Replay, STEP_LIMIT, splice_store
from tests.residency_p3_c5 import PARTS, BootTrace, linked_resources, pack
from tests.test_console_serial import TestSerialVariant
from tests.test_fs_selftest_sim import FsSelftestSimBase
from tests.test_production_shell import CARD_PROMPT, ProductionShellReplay
from tests.test_xmem_selftest_sim import POOL_STEP_LIMIT
from tools import kernelplace, modpack, pack_image, romfspack

STAGE = "p3-c6"
IMAGES = {
    "production": ("build", "konaos.bin"),
    "serial": ("build-console-serial-selftest", "konaos-console-serial-selftest.bin"),
    "fs": ("build-fs-selftest", "konaos-fs-selftest.bin"),
    "ipc": ("build-ipc-selftest", "konaos-ipc-selftest.bin"),
    "namespace": ("build-ns-selftest", "konaos-ns-selftest.bin"),
    "xmem": ("build-xmem-selftest", "konaos-xmem-selftest.bin"),
    "phase": ("build-phase", "konaos.bin"),
}
FROZEN = (
    "build/sys/modules/shell.exe",
    "build/sys/modules/monitor.exe",
    "build/sys/modules/fs_child.exe",
    "build-console-serial-selftest/sys/modules/shell.exe",
    "build-console-serial-selftest/sys/modules/monitor.exe",
    "build-fs-selftest/sys/modules/known.bin",
)
FROZEN_ROLES = ("production", "serial", "fs")
SCOPES = ("sr_code_depth", "sr_data5_depth", "sr_data6_depth", "sr_code_top",
          "sr_data5_top", "sr_data6_top", "sr_cont_view")


def home_directory(output):
    """Confirm that the named receipt directory stays under the output root."""
    home = output / STAGE
    sr.require(not home.is_symlink() and home.resolve().parent == output,
               "invalid service integration output owner")
    return home


def required_paths():
    """List the checked image, app symbol and independent binary inputs."""
    paths = ["build/sim/libz80core.so"]
    for directory, image in IMAGES.values():
        paths.extend(f"{directory}/{part}" for part in (image, *PARTS))
    directory, _ = IMAGES["serial"]
    paths.extend(f"{directory}/sys/user/{app}/{app}.map" for app in ("shell", "monitor"))
    directory, _ = IMAGES["ipc"]
    plan = kernelplace.load_plan(kernelplace.CONFIG, "production", system="ipc")
    paths.extend(f"{directory}/{name}.{suffix}" for name in plan["order"]
                 for suffix in ("rel", "lst"))
    return paths


def build(output):
    """Seal already built normal images and independently frozen applications."""
    home = home_directory(output)
    home.mkdir(exist_ok=True)
    out = home / ("build-" + uuid.uuid4().hex)
    out.mkdir()
    source = sr.identity()
    inputs = [(sr.ROOT / path, out / path) for path in required_paths()]
    inputs.extend((output / "frozen" / path, out / "frozen" / path) for path in FROZEN)
    for origin, target in inputs:
        sr.require(origin.is_file(), f"missing required integration input {origin}")
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(origin, target)
    (out / "frozen-images").mkdir()
    for role in FROZEN_ROLES:
        image, recovery = frozen_image(out, role)
        (out / f"frozen-images/{role}.bin").write_bytes(image)
        (out / f"frozen-images/{role}.romfs").write_bytes(recovery)
    sr.require_identity(source, sr.identity())
    receipt = {"source": source, "artifacts": sr.artifact_rows(out)}
    sr.write(out / "RECEIPT.json", receipt)
    latest = {"directory": out.name, "receipt": sr.digest(out / "RECEIPT.json")}
    sr.write(home / "LATEST.json", latest)
    return {**latest, "artifacts": len(receipt["artifacts"])}


def checked_images(out):
    """Repack each link and confirm that absent driver zones have no boot backing."""
    results = {}
    for role, (directory, image) in IMAGES.items():
        base = out / directory
        plan = sr.read(base / "placement.json")
        link = sr.read(base / "konaos.checked.json")
        kernelplace.validate_plan(plan, kernelplace.CONFIG, system=plan["system"],
                                  ioc_phase=role == "phase")
        sr.require(plan["inputs"] == link["inputs"], f"{role}: stale checked link")
        repacked, _ = pack(base, link)
        sr.require(repacked == (base / image).read_bytes(), f"{role}: packing differs")
        unbacked = set()
        if role in ("namespace", "xmem"):
            omitted = {"driver_file", "driver_font", "driver_cache", "driver_extension"}
            sr.require(omitted.isdisjoint(plan["rom_load"]) and omitted.isdisjoint(link["providers"]),
                       f"{role}: unused driver zone has backing")
            sr.require(not link["driver_api"]["vdp_stack"], f"{role}: unexpected VDP stack")
            unbacked = {page for name in omitted for page in plan["zones"][name]["pages"]}
            allocated = {page for name in plan["bootstrap"]["reserve"]
                         for page in plan["zones"][name]["pages"]}
            sr.require(unbacked.isdisjoint(allocated), f"{role}: unused driver page is reserved")
        resources = linked_resources(base)
        results[role] = {"drivers": link["driver_order"], "sha256": sr.digest(base / image),
                         "reserved_page_count": len(resources["reserved_pages"]),
                         "reserved_page_ids": sorted(resources["reserved_pages"]),
                         "unbacked_driver_page_ids": sorted(unbacked),
                         "resources": resources}
    return results


def frozen_image(out, role):
    """Pack the checked configuration with the independently frozen inputs."""
    directory, _ = IMAGES[role]
    base = out / directory
    geometry = romfspack.load_geometry(kernelplace.MEMORY)
    _, rows = romfspack.parse_image((base / "sys/recovery.romfs").read_bytes(), geometry)
    overrides = {artifact.rsplit("/", 1)[-1]: (out / "frozen" / artifact).read_bytes()
                 for artifact in FROZEN if artifact.startswith(f"{directory}/")}
    sr.require(overrides.keys() <= {row["name"] for row in rows}, "frozen store input is absent")
    recovery = romfspack.build_image([(row["name"].encode("ascii"), row["flags"],
                                      overrides.get(row["name"], row["payload"]))
                                     for row in rows], geometry)
    packed, _ = pack(base, sr.read(base / "konaos.checked.json"), recovery=recovery)
    return packed, recovery


def frozen_records(out):
    """Verify both origins and replay the independently packed serial application."""
    result = {}
    for role in FROZEN_ROLES:
        directory, normal_image = IMAGES[role]
        packed, recovery = frozen_image(out, role)
        selected = out / f"frozen-images/{role}.bin"
        sr.require(packed == selected.read_bytes() and
                   recovery == (out / f"frozen-images/{role}.romfs").read_bytes(),
                   f"{role}: frozen image packing differs")
        _, records = romfspack.parse_image(recovery)
        artifacts = {}
        for artifact in FROZEN:
            if artifact.startswith(f"{directory}/"):
                name = artifact.rsplit("/", 1)[-1]
                payload = next(row["payload"] for row in records if row["name"] == name)
                sr.require(payload == (out / "frozen" / artifact).read_bytes(),
                           f"{artifact}: frozen payload changed")
                artifacts[artifact] = sr.digest(out / "frozen" / artifact)
        result[role] = {"artifacts": artifacts, "image_sha256": sr.digest(selected),
                        "ordinary_bytes_equal": packed == (out / directory / normal_image).read_bytes()}
    replay = TestSerialVariant("test_the_shell_runs_on_the_serial_lane")
    replay.root = str(out)
    replay.load_image()
    replay.image = (out / "frozen-images/serial.bin").read_bytes()
    replay.test_the_shell_runs_on_the_serial_lane()
    result["serial"]["session"] = "shell, child monitor, return and relaunch"
    for role in ("production", "fs"):
        sr.require(result[role]["ordinary_bytes_equal"],
                   f"{role}: run a matched frozen workload for the distinct image")
    return result


def serial_verdict(out, role, marker, *, earlier=(), limit=STEP_LIMIT):
    """Reach one required acceptance marker in a normal serial image."""
    replay = Replay.open(*IMAGES[role], root=str(out))
    z = replay.make_cpu()
    replay.start_kernel(z)
    finish = replay.run_until(z, (marker,), limit=limit)
    transcript = replay.transcript(z)
    sr.require(marker in transcript and all(value in transcript for value in earlier) and
               "FAIL" not in transcript,
               f"{role}: failing transcript {transcript[-400:]}")
    return {"marker": marker, "completion_step": finish, "step_limit": limit, "tstates": z.tstates}


def filesystem_verdict(out):
    """Exercise the card-backed filesystem and child exit from a real serial boot."""
    replay = FsSelftestSimBase.open(*IMAGES["fs"], root=str(out))
    z, transcript = replay.boot()
    sr.require("fs-selftest: PASS\r\n" in transcript and "fs-child: PASS" in transcript
               and "FAIL" not in transcript, "card-backed filesystem replay failed")
    plan = sr.read(out / IMAGES["fs"][0] / "placement.json")
    targets = {"_kos_event_return": "nucleus", "_kos_process_launch": "common",
               "_kos_process_resume": "common", "_kos_event_notify": "services",
               "_kos_object_dispatch": "vfs", "_vfs_process_exit": "vfs",
               "_ipc_syscall_call_object": "nucleus"}
    boundaries, physical = {}, {}
    for name, zone in targets.items():
        pc = replay.syms[name] & 0xFFFF
        slot, offset = divmod(pc, plan["page"])
        backing = plan["zones"][zone]
        page = backing["pages"][backing["slots"].index(slot)]
        boundaries[pc] = name
        physical[pc] = page * plan["page"] + offset
    seen = Counter()
    maximum = {}
    allocation_maps = {}
    runs = {}
    launched, exiting = [], []

    def transfer(_):
        if (z.mapper.map_enable and z.mapper.dat_bank == 0 and
                z.mapper.physical(z.pc) == physical[z.pc]):
            name = boundaries[z.pc]
            if name in ("_kos_event_return", "_kos_process_launch", "_kos_process_resume"):
                sr.require(not any(replay.read(z, field) for field in SCOPES),
                           f"retained foreground system scope at {name}")
            seen[name] += 1
            live = physical_census(replay, z, plan)
            if name == "_kos_process_launch":
                page = z.rd(z.hl)
                rows = [row for row in live["processes"] if row["page_zero"] == page]
                sr.require(len(rows) == 1, "launch does not identify one process row")
                launched.append((rows[0]["pid"], page))
            elif name == "_vfs_process_exit":
                pid = z.a
                sr.require(pid < 7, "VFS exit does not identify a process")
                page = replay.nucleus_bytes(z, replay.syms["_process_table"] + 5 * pid + 1, 1)[0]
                exiting.append((pid, page))
            allocation_maps.setdefault(live["map"], dict(live, boundary=name))
            if live["total"] > maximum.get("total", 0):
                maximum.update(live, boundary=name)

    for case, command in (
        ("handler", "X /system/events.exe watch"),
        ("child", "X /system/events.exe run /system/fs_child.exe tail-42"),
    ):
        since = len(z.sio_tx)
        before = seen.copy()
        idle = physical_census(replay, z, plan)
        maximum.clear()
        allocation_maps.clear()
        launched.clear()
        exiting.clear()
        z.sio_rx.extend(command.encode("ascii") + b"\r")
        done = replay.drive(z, STEP_LIMIT, boundaries, transfer,
                            tick=lambda _: b"events: PASS\r\n" in bytes(z.sio_tx)[since:])
        fresh = replay.transcript(z)[since:]
        sr.require(done is not None and "events: PASS\r\n" in fresh and "FAIL" not in fresh,
                   f"{case}: integrated event replay failed {fresh[-400:]}")
        # PASS precedes process teardown. Observe the same physical entries
        # through the return to the parent prompt, regardless of timer phase.
        def at_prompt(_):
            return b"Z80> " in bytes(z.sio_tx)[since:]

        if not at_prompt(None):
            done = replay.drive(z, STEP_LIMIT, boundaries, transfer, tick=at_prompt)
            sr.require(done is not None, f"{case}: parent prompt did not return")
        settled = physical_census(replay, z, plan)
        sr.require(settled == idle, f"{case}: filesystem fixture did not restore its parent owners")
        sr.require(sorted(exiting) == sorted(launched),
                   f"{case}: VFS exit did not retire the launched process identities")
        runs[case] = {"launch_ids": list(launched), "exit_ids": list(exiting),
                      "boundaries": dict(seen - before), "transcript": fresh, "before": idle,
                      "largest_boundary_census": dict(maximum), "after": settled,
                      "unique_boundary_ownership": list(allocation_maps.values())}
    sr.require(all(runs["handler"]["boundaries"].get(name, 0) > 0 for name in
                   ("_kos_event_notify", "_kos_event_return", "_kos_object_dispatch",
                    "_ipc_syscall_call_object", "_vfs_process_exit")) and
               runs["child"]["boundaries"].get("_kos_process_launch", 0) >= 2 and
               runs["child"]["boundaries"].get("_kos_process_resume", 0) >= 1 and
               "fs-child: stdout ok" in runs["child"]["transcript"],
               "missing mapped handler or nested-child transfer")
    return {"tstates": z.tstates, "transcript": transcript, "events": runs}


def dependency_controls(out):
    """Check the sealed linked dependency order and two semantic refusals."""
    base = out / IMAGES["ipc"][0]
    plan = sr.read(base / "placement.json")
    files = [base / (name + ".rel") for name in plan["order"]]
    link = kernelplace.verify_link(plan, files, base / "konaos.map", base / "konaos.ihx",
                                  system="ipc")
    sr.require(link == sr.read(base / "konaos.checked.json"), "sealed IPC link differs")
    owners = {}
    for name in ("vfs", "echo"):
        row = link["drivers"][name]
        endpoint = row["endpoints"][0]
        sr.require(any(dep["class"] == endpoint["class"] and dep["number"] == endpoint["number"]
                       for dep in row["dependencies"]), f"{name}: own endpoint is not resolved")
        owners[name] = endpoint["number"]

    forward = deepcopy(plan)
    order = forward["driver_order"]
    order.remove("fat")
    order.insert(order.index("vfs") + 1, "fat")
    invalid = deepcopy(plan)
    endpoints = invalid["driver_manifests"]["echo"]["endpoints"]
    second = {**endpoints[0], "class": 31, "dispatch": "c6_missing_fixture_entry"}
    endpoints.append(second)
    for control, expected in ((forward, "vfs: dependency (19, 0) is not installed"),
                              (invalid, "echo: missing linked entry")):
        # Exercise the semantic checker after mutation. The normal CLI rejects
        # an edited plan before checking any object or publication.
        try:
            kernelplace._verify_resolved(control, files, base / "konaos.map", base / "konaos.ihx")
        except kernelplace.PlacementError as error:
            sr.require(expected in str(error), str(error))
        else:
            raise ValueError("invalid fixture dependency plan was accepted")
    return {"self_endpoints": owners, "forward_refused": True, "partial_endpoint_refused": True}


def partial_endpoint_refusal(out):
    """Boot the IPC fault control with one good and one invalid echo endpoint."""
    directory, image = IMAGES["ipc"]
    replay = Replay.open(directory, image, root=str(out))
    link = replay.checked_link
    files = replay.romfs_entries()
    record = files["echo.mod"]["payload"]
    sr.require(record[4] == 1, "echo fault control needs exactly one original endpoint")
    endpoint_end = modpack.HEADER_SIZE + modpack.ENDPOINT_SIZE
    invalid = struct.pack("<BBBBHH", 31, 0, 1, 0, 12, 0xFFFF)
    files["echo.mod"]["payload"] = record[:4] + b"\2" + record[5:endpoint_end] + invalid + record[endpoint_end:]
    recovery = romfspack.build_image(
        [(name.encode("ascii"), file["flags"], file["payload"]) for name, file in files.items()],
        replay.geometry())
    try:
        pack_image.check_driver_store(recovery, link, kernelplace.MEMORY)
    except pack_image.LayoutError as error:
        sr.require(str(error) == "recovery driver bindings do not match the checked linked image",
                   str(error))
    else:
        raise ValueError("checked recovery packing accepted the invalid second endpoint")
    replay.image = splice_store(replay.image, recovery)
    z = replay.make_cpu()
    replay.start_kernel(z)
    replay.run_until(z, ("driver loader: echo.mod: invalid",), limit=STEP_LIMIT)
    z.run(STEP_LIMIT, halt=True)
    slots = replay.syms["_ipc_host_slot"]
    installed = {}
    for name in ("echo", "con", "irqx"):
        number = link["drivers"][name]["endpoints"][0]["number"]
        installed[name] = replay.nucleus_bytes(z, slots + number, 1)[0]
    sr.require(z.halted and not z.iff1 and installed["echo"] != 0 and
               installed["con"] == installed["irqx"] == 0 and
               replay.read(z, "_process_running_pid") == 0xFF,
               "boot continued after a partially installed driver failed")
    return {"installed_slots": installed, "transcript": replay.transcript(z)}


def binding_refusals(out):
    """Use the minimal boot's real admission boundary to refuse absent views."""
    directory, image = IMAGES["xmem"]
    replay = Replay.open(directory, image, root=str(out))
    plan = sr.read(out / directory / "placement.json")
    entry = replay.syms["_ipc_driver_binding_valid"] & 65535
    slot, offset = divmod(entry, 8192)
    zone = plan["zones"]["loader"]
    backing = (zone["pages"][zone["slots"].index(slot)] << 13) + offset
    bindings = plan["driver_bindings"]
    absent_code = kernelplace.prepared_binding(plan, bindings["driver_file"], "code")["id"]
    results = {}
    for case in ("absent_code", "absent_data"):
        z = replay.make_cpu()
        replay.start_kernel(z)
        seen = []

        def at_validation(_):
            if z.mapper.map_enable and z.mapper.dat_bank == 0 and z.mapper.physical(entry) == backing:
                seen.append((z.de, replay.read(z, "_endpoint_count")))
                if case == "absent_code":
                    z.de = (z.de & 0xFF00) | absent_code
                else:
                    z.de |= 0x0200
                return True

        sr.require(replay.drive(z, STEP_LIMIT, {entry}, at_validation) is not None and seen,
                   "minimal image did not reach its linked admission gate")
        replay.run_until(z, ("driver loader: sio.mod: invalid",), limit=STEP_LIMIT)
        original_binding, endpoints = seen[0]
        sr.require(replay.read(z, "_endpoint_count") == endpoints,
                   "refused driver published an endpoint")
        results[case] = {"original_binding": original_binding, "at": hex(backing)}
    return results


def bulk_admission(out):
    """Observe the publication gate with selected and absent bulk backing."""
    cases = (
        ("none", "namespace", "sio", None, False, True),
        ("absent_cache", "namespace", "sio", (1, 1), False, False),
        ("absent_font", "namespace", "sio", (2, 1), False, False),
        ("cache", "production", "iocfat", None, False, True),
        ("font", "production", "v9958", None, False, True),
        ("cache_tail_unowned", "production", "iocfat", None, True, False),
        ("cache_prefix", "production", "iocfat", (1, 16384), True, True),
        ("none_with_size", "namespace", "sio", (0, 1), False, False),
        ("empty_cache", "production", "iocfat", (1, 0), False, False),
        ("oversize_cache", "production", "iocfat", (1, 24577), False, False),
        ("oversize_font", "production", "v9958", (2, 8193), False, False),
        ("unknown_kind", "namespace", "sio", (3, 1), False, False),
    )
    observations = {}
    failures = []
    for name, role, driver, override, unown_tail, allowed in cases:
        directory, image = IMAGES[role]
        replay_type = ProductionShellReplay if role == "production" else Replay
        replay = replay_type.open(directory, image, root=str(out))
        plan = sr.read(out / directory / "placement.json")
        linked = replay.checked_link["drivers"][driver]
        number = linked["endpoints"][0]["number"]
        entry = replay.syms["_ipc_install_endpoint"] & 0xFFFF
        page_size = plan["page"]
        loader = plan["zones"]["loader"]
        slot, offset = divmod(entry, page_size)
        physical_entry = loader["pages"][loader["slots"].index(slot)] * page_size + offset
        z = replay.make_cpu()
        replay.start_kernel(z)

        def admitted_record(_):
            if (z.mapper.dat_bank == 0 and z.mapper.physical(entry) == physical_entry
                    and z.rd(z.hl + 4) == number):
                return True

        sr.require(replay.drive(z, STEP_LIMIT, {entry}, admitted_record) is not None,
                   f"{name}: did not find the selected mapped endpoint")
        # Packed ipc_endpoint_record and SDCC's first pointer in HL.
        record = z.hl
        actual = z.rd(record + 9), z.rd16(record + 10)
        sr.require(actual == (linked["bulk"], linked["bulk_size"]),
                   f"{name}: runtime bulk record differs from checked metadata")
        kind, size = override if override is not None else actual
        for index, byte in enumerate(bytes([kind]) + size.to_bytes(2, "little")):
            z.wr(record + 9 + index, byte)
        owner_table = replay.nucleus_address(replay.syms["_kos_page_owner"])
        cache_tail = plan["zones"]["driver_cache"]["pages"][-1]
        if unown_tail:
            sr.require(z.phys[owner_table + cache_tail - 0x80] == 0x80,
                       f"{name}: selected tail page was not reserved by boot")
            z.phys[owner_table + cache_tail - 0x80] = 0

        def publication():
            return (replay.read(z, "_endpoint_count"),
                    replay.nucleus_bytes(z, replay.syms["_ipc_host_slot"], 13),
                    replay.nucleus_bytes(z, replay.syms["_endpoints"], 12 * 13))

        before = publication()
        owners = bytes(z.phys[owner_table:owner_table + 128])
        if name.startswith("absent_"):
            zone = plan["zones"]["driver_" + name.removeprefix("absent_")]
            sr.require(all(owners[page - 0x80] == 0 for page in zone["pages"]),
                       f"{name}: control unexpectedly has selected bulk backing")
        return_pc, return_sp = z.rd16(z.sp), z.sp + 2
        return_backing = z.mapper.physical(return_pc)

        def returned(_):
            if (z.sp == return_sp and z.mapper.dat_bank == 0
                    and z.mapper.physical(return_pc) == return_backing):
                return True

        sr.require(replay.drive(z, STEP_LIMIT, {return_pc}, returned) is not None,
                   f"{name}: did not return to the mapped loader")
        after = publication()
        ownership_intact = owners == bytes(z.phys[owner_table:owner_table + 128])
        observations[name] = {"record": [kind, size], "endpoint": number, "status": z.a,
                              "count": [before[0], after[0]], "slot": after[1][number],
                              "publication_unchanged": after == before,
                              "owners_unchanged": ownership_intact}
        if allowed:
            valid = z.a == 0 and after[0] == before[0] + 1 and after[1][number] == after[0]
        else:
            valid = z.a == 0xFE and after == before
            if valid:
                message = f"driver loader: {driver}.mod: invalid"
                replay.run_until(z, (message,), limit=STEP_LIMIT)
                z.run(STEP_LIMIT, halt=True)
                halted = (z.halted and not z.iff1 and publication() == before
                          and bytes(z.phys[owner_table:owner_table + 128]) == owners)
                observations[name]["loader_halted"] = halted
                valid = halted
        if not valid or not ownership_intact:
            failures.append((name, observations[name]))
    sr.require(not failures, f"bulk admission controls failed: {failures}")
    return observations


def allocation_purpose(replay, z, plan, owners, processes):
    """Confirm process image pages and application XMEM independently of ownership tags."""
    c = plan["constants"]
    first, count = c["KOS_DAT_SRAM_FIRST"], c["KOS_DAT_SRAM_PAGES"]
    sr.require(len(owners) == count and
               replay.read(z, "_kos_page_free") == owners.count(0),
               "launch ownership does not match the allocator")
    system = [first + at for at, owner in enumerate(owners) if owner == c["SR_ALLOCATOR_TAG"]]
    reserved = {page for zone in plan["bootstrap"]["reserve"] for page in plan["zones"][zone]["pages"]}
    sr.require(reserved <= set(system), "launch lost a linked system page")
    app_objects = {}
    metadata = plan["zones"]["metadata"]
    xmem, offset = divmod(replay.syms["_xmem_table"] & 65535, plan["page"])
    backing = metadata["pages"][metadata["slots"].index(xmem)]
    width = c["SR_OBJECT_SIZE"]
    table_byte = backing * plan["page"] + offset
    sr.require(offset + c["SR_OBJECT_MAX"] * width <= plan["page"], "XMEM table spans metadata pages")
    for index in range(c["SR_APPLICATION_OBJECTS"]):
        at = table_byte + index * width
        used, pid, generation, count, _, kind, _, _ = z.phys[at:at + 8]
        if used:
            sr.require(generation and 0 < count <= 16 and kind in (1, 2),
                       "unexpected live application object")
            pages = list(z.phys[at + 8:at + 8 + count])
            sr.require(len(set(pages)) == count and all(first <= page < first + len(owners) and
                       owners[page - first] == pid + 1 for page in pages),
                       "application object does not own its recorded pages")
            app_objects.setdefault(pid, []).append({"row": index, "generation": generation,
                                                    "type": kind, "pages": pages})
    dat = replay.syms["_kos_dat_images"]
    images = replay.nucleus_bytes(z, dat, replay.syms["_kos_dat_images_end"] - dat)
    covered = set(system) | {first + at for at, owner in enumerate(owners) if not owner}
    for process in processes:
        pid = process["pid"]
        primary = list(images[pid * 8:pid * 8 + 7])
        objects = app_objects.pop(pid, [])
        extra = [page for obj in objects for page in obj["pages"]]
        sr.require(primary[0] == process["page_zero"] and
                   len({*primary, *extra}) == len(primary) + len(extra) and
                   set(primary + extra) == set(process["pages"]),
                   "application pages differ from its actual primary and object records")
        covered.update(process["pages"])
        process.update(primary_image=primary, application_objects=objects)
    lifecycle_tags = {f"{owner:02x}": [first + at for at, value in enumerate(owners) if value == owner]
                      for owner in set(owners) if c["SR_LIFECYCLE_TAG_FIRST"] <= owner <= c["SR_LIFECYCLE_TAG_LAST"]}
    sr.require(not app_objects and not lifecycle_tags and len(covered) == len(owners),
               f"launch has unclassified physical owners: lifecycle={lifecycle_tags}")
    return {"system_pages": system, "system_additional_pages": sorted(set(system) - reserved),
            "lifecycle_tags": lifecycle_tags, "application_metadata_backing": backing}


def physical_census(replay, z, plan=None):
    """Capture exact allocator owner bytes and live process rows at a boundary."""
    owners = replay.nucleus_bytes(z, replay.syms["_kos_page_owner"], 128)
    counts = Counter(f"{owner:02x}" for owner in owners if owner)
    # Seven packed five-byte process rows. Free rows retain irrelevant old fields.
    table = replay.nucleus_bytes(z, replay.syms["_process_table"], 7 * 5)
    processes = []
    for pid in range(7):
        state, page, parent = table[5 * pid:5 * pid + 3]
        pages = [0x80 + at for at, owner in enumerate(owners) if owner == pid + 1]
        # process_exit detaches the row before VFS teardown and page release.
        if state or plan and pages:
            sr.require(page in pages, f"process {pid} has no owned page zero")
            processes.append({"pid": pid, "parent": parent, "state": state, "page_zero": page,
                              "pages": pages})
    purpose = allocation_purpose(replay, z, plan, owners, processes) if plan else {}
    return {"total": sum(counts.values()), "owners": dict(counts), "map": owners.hex(),
            "processes": processes, **purpose}


def production_child(out):
    """Trace direct and nested child launch and return through the production shell."""
    replay = ProductionShellReplay.open(*IMAGES["production"], root=str(out))
    fs = Replay.open(*IMAGES["fs"], root=str(out))
    events = fs.romfs_entries()["events.exe"]["payload"]
    z = replay.make_cpu(card=True, files={"EVENTS.EXE": events})
    replay.run_to(z, CARD_PROMPT)
    replay.idle(z)
    plan = sr.read(out / IMAGES["production"][0] / "placement.json")
    initial = physical_census(replay, z, plan)
    working = tuple(z.mapper.entries[8:16])
    home = plan["contexts"]["system"]["pages"]

    def check_wait():
        state = replay.syms["kos_dat_state"]
        mirrors = replay.nucleus_bytes(z, state, 16)
        sr.require(z.halted and z.iff1 and z.mapper.dat_bank == 1 and
                   z.mapper.entries[3:5] == home[3:5] and mirrors == bytes(z.mapper.entries) and
                   not any(replay.read(z, name) for name in SCOPES),
                   "shell input wait did not settle its system state")

    launch = replay.syms["_kos_process_launch"] & 65535
    check_wait()
    result = {}
    for name, command, count, verdicts in (
        ("direct", b"fs_child tail-42\r", 1, ("fs-child: PASS", "[exit 42]")),
        ("nested", b"/EVENTS.EXE run /system/fs_child.exe tail-42\r", 2,
         ("fs-child: PASS", "status 42", "events: PASS")),
    ):
        launches = []

        def observe_launch(_):
            if z.mapper.dat_bank == 0 and z.mapper.physical(launch) == replay.nucleus_address(launch):
                sr.require(not any(replay.read(z, field) for field in SCOPES),
                           "production launch retained foreground system scopes")
                launches.append(physical_census(replay, z, plan))
                if len(launches) == count:
                    return True

        since = len(z.glyphs)
        z.hid.hid_queue.extend(command)
        hit = replay.drive(z, STEP_LIMIT, {launch}, observe_launch)
        sr.require(hit is not None, f"{name}: {len(launches)} common launches, "
                   f"transcript {replay.trace(z, since)[-400:]}")
        replay.run_to(z, CARD_PROMPT, since=since)
        transcript = replay.trace(z, since)
        replay.idle(z)
        check_wait()
        final = physical_census(replay, z, plan)
        sr.require(all(verdict in transcript for verdict in verdicts),
                   f"{name}: production workload failed: " + transcript[-400:])
        sr.require(initial == final and working == tuple(z.mapper.entries[8:16]),
                   f"{name}: shell did not recover its exact ownership")
        result[name] = {"launches": launches, "final": final, "transcript": transcript}
    return {"initial": initial, "working_pages": working, **result}


def verify(output):
    """Authenticate the sealed artifacts and exercise them without rebuilding."""
    home = home_directory(output)
    latest = sr.read(home / "LATEST.json")
    out = (home / latest["directory"]).resolve()
    sr.require(out.parent == home and sr.digest(out / "RECEIPT.json") == latest["receipt"],
               "service integration receipt differs")
    receipt = sr.read(out / "RECEIPT.json")
    sr.require_identity(receipt["source"], sr.identity())
    paths = {row["path"] for row in receipt["artifacts"]}
    frozen = {f"frozen/{path}" for path in FROZEN} | {
        f"frozen-images/{role}.{suffix}" for role in FROZEN_ROLES for suffix in ("bin", "romfs")}
    sr.require(paths == set(required_paths()) | frozen,
               "missing or unexpected service integration artifacts")
    for row in receipt["artifacts"]:
        sr.checked_file(out, row)
    sr.require(sr.digest(out / "build/sim/libz80core.so") ==
               sr.digest(sr.ROOT / "build/sim/libz80core.so"), "simulator differs from sealed core")
    return {
        "receipt": latest["receipt"],
        "images": checked_images(out),
        "frozen": frozen_records(out),
        "dependencies": dependency_controls(out),
        "partial_endpoint": partial_endpoint_refusal(out),
        "binding_refusals": binding_refusals(out),
        "bulk_admission": bulk_admission(out),
        "production_child": production_child(out),
        "serial": BootTrace(out, IMAGES["serial"][0]).run(),
        "namespace": serial_verdict(out, "namespace", "ns selftest: OK\r\n"),
        "xmem": serial_verdict(out, "xmem", "xmem-selftest: PASS\r\n", limit=POOL_STEP_LIMIT),
        "ipc": serial_verdict(out, "ipc", "ipccopy: PASS\r\n", earlier=("ipc: PASS\r\n",)),
        "fs": filesystem_verdict(out),
    }
