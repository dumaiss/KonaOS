"""Build and replay the checked nucleus pre-service boot."""

from collections import Counter
from copy import deepcopy
from pathlib import Path
import re
import struct
import uuid

from tests import residency_p3_c1 as c1, residency_p3_c2 as c2, system_residency as sr
from tools import exepack, kernelplace as kp, pack_image, romfspack

STAGE = "p3-c3"
SPEC = sr.ROOT / "tests/target/residency/p3_c3.json"
PROFILE = "nucleus_boot"


def prepare(fixture, failure=None):
    z = fixture.fresh()
    z.pc = fixture.addr("c3_boot_prepare")
    z.sp = 0
    initial = c1.native.mirrors(z)
    mappings = c1.native.hw(z)
    stack_floor = 0x10000
    trace = []
    packet = fixture.addr("_kos_boot_inputs")
    if failure == "binding":
        z.phys[fixture.physical(packet)] = 0
    elif failure == "mapping":
        # The nucleus code still fits in entry 1. An incorrect slot 2 must
        # be refused before touching allocator or manager state.
        z.phys[c1.native.DAT + 2] = 0x91
        z.mapper.io_write(2, 0x91)
        initial = c1.native.mirrors(z)
        mappings = c1.native.hw(z)
    owners_before = fixture.data(z, "_kos_page_owner", 128)
    ready = fixture.physical(fixture.addr("sr_system_ready"))
    publication = fixture.addr("sr_system_publish_ready")
    for _ in range(820000):
        if z.pc == fixture.addr("c3_boot_done"):
            break
        page = z.mapper.physical(z.pc) >> 13
        if not trace or trace[-1] != page:
            trace.append(page)
        sr.require(page in (0x81, 0x83), f"unexpected pre-service fetch {page:02x}:{z.pc:04x}")
        sr.require(not z.iff1 and not z.iff2, "pre-service setup unmasked interrupts")
        if z.sp:
            stack_floor = min(stack_floor, z.sp)
            sr.require(z.sp >= 0xFE88 and z.mapper.physical(z.sp - 1) >> 13 == 0xFF,
                       "pre-service stack lost its common backing")
        if z.pc == publication:
            sr.require(z.phys[ready] == 0, "manager published before setup completed")
        z.step()
    else:
        raise ValueError("pre-service setup did not complete")
    sr.require(z.sp == 0 and c1.native.mirrors(z) == initial and c1.native.hw(z) == mappings,
               "pre-service setup did not restore mapping and common SP")
    result = (0xFFFE if failure else 0)
    sr.require(z.de == result and z.phys[ready] == (0 if failure else 1),
               "pre-service result or publication differs")
    if failure == "binding":
        pinned_bytes = fixture.counts["SR_PINNED_MAX"] * fixture.counts["KOS_VIEW_SIZE"]
        sr.require(fixture.data(z, "sr_views", pinned_bytes) == bytes(pinned_bytes),
                   "refused boot left prepared rows")
        owner_bytes = fixture.data(z, "_kos_page_owner", 128)
        sr.require(owner_bytes.count(0x80) > 0 and
                   fixture.data(z, "_kos_page_free") == bytes([owner_bytes.count(0)]),
                   "terminal binding refusal did not leave coherent reserved ownership")
    if failure == "mapping":
        sr.require(fixture.data(z, "_kos_page_owner", 128) == owners_before,
                   "initial map refusal mutated page ownership")
    if not failure:
        manager = fixture.checked["providers"]["manager"]
        for kind in ("code", "data"):
            binding = manager[kind]
            sr.require(fixture.data(z, "sr_views", 13, binding["view"] * 13) == bytes(binding["prepared"]),
                       "published view differs from actual linked provider")
            for page in binding["pages"]:
                sr.require(fixture.data(z, "_kos_page_owner", offset=page - 0x80) == b"\x80",
                           "provider backing was not reserved")
    return {"t": z.tstates, "stack_bytes": 0x10000 - stack_floor, "fetch_pages": trace,
            "de": z.de, "ready": z.phys[ready]}


def manager_gate_stack(fx):
    z = fx.ready()
    base, top = (fx.addr(name) for name in ("kos_gate_stack", "kos_gate_stack_top"))
    case = []
    z.sp = top
    request = fx.physical(base + 8)
    block = 0x100
    fx.put(z, "_process_running_pid", 0)
    z.phys[fx.physical(block):fx.physical(block) + 4] = struct.pack("<HH", 32, 0)
    prior = fx.mapping_state(z)

    def invoke(op, value, block=0):
        packet = struct.pack("<BBHHHHHBHHHHHHHH", op, value, 0, 0, 0, 0, 0,
                             0, 0, 0, 0, 0, 0, 0, block, 0)
        z.phys[request:request + len(packet)] = packet
        z.hl = base + 8
        stack = [top]

        def monitor(cpu, _):
            stack[0] = min(stack[0], cpu.sp)
            sr.require(base <= cpu.sp <= top, "manager escaped the common syscall stack")

        metrics = fx.call(z, "_kos_xmem_system_invoke", hook=monitor)
        sr.require(fx.mapping_state(z)[:5] == prior[:5], "manager did not restore gate context")
        return {"t": metrics["t"], "stack_bytes": top - stack[0], "out": metrics["out"]}

    case.append(invoke(6, 0x20, block))
    handle = int.from_bytes(fx.data(z, "c1_sys_result", 2), "little")
    sr.require(z.de == 0 and handle and fx.data(z, "c1_sys_status") == b"\0",
               "manager failed the public allocation dispatch")
    page = fx.object(z, handle)[8]
    sr.require(fx.object(z, handle)[:2] == b"\1\0" and page >= 0x80,
               "allocated object lacks caller ownership")
    case.append(invoke(7, 0))
    sr.require(z.de == 0 and fx.object(z, handle)[0] == 0 and
               fx.data(z, "_kos_page_owner", offset=page - 0x80) == b"\0",
               "manager process teardown leaked public object backing")
    z.sp = base + 170
    z.hl = base + 8
    blocked = fx.call(z, "_kos_xmem_system_invoke")
    sr.require(z.de == 0xFFFC and not blocked["out"], "shallow gate stack did not refuse before mapping")
    return {"alloc": case[0], "release": case[1], "stack_refusal": blocked}


CASES = {**c2.CASES, "production-pre-service": prepare,
         "manager-gate-stack": manager_gate_stack,
         "equivalent-code": c1.equivalent_code,
         "negative-linked-layout": c1.negative_layout,
         "pre-service-binding-refusal": lambda fx: prepare(fx, "binding"),
         "pre-service-map-refusal": lambda fx: prepare(fx, "mapping")}


def expect_check_refusal(check, message):
    try:
        check()
    except (kp.PlacementError, kp.mapcheck.MapError) as error:
        sr.require(message in str(error), f"unexpected placement refusal: {error}")
        return str(error)
    else:
        sr.require(False, f"placement accepted negative case: {message}")


def production_layout(out, *, build=False):
    plan = kp.load_plan(c2.CONFIG, "production")
    objects = out / "production"
    paths = [objects / (name + ".rel") for name in plan["order"]]
    sr.require(plan == sr.read(objects / "placement.json"), "stale production layout plan")
    link = out / "production-layout.ihx"
    if build:
        modules = kp.read_objects(plan, paths)
        c1.native.run(out / "command.log", ["sdldz80", "-n", "-m", "-w", "-i", str(link),
                                           *kp.link_flags(plan, modules), *map(str, paths)], out)
    report = kp.verify_pending_link(plan, paths, link.with_suffix(".map"), link)
    if build:
        sr.write(out / "production-audit.json", report)
    else:
        sr.require(report == sr.read(out / "production-audit.json"), "stale production audit report")
    _, symbols = kp.mapcheck.parse_map(link.with_suffix(".map").read_text())
    image = kp.ihx.parse_ihx(link.read_text(), top=0x100000)
    reservations = dict(report["reservations"])
    reservations["graph"] = {"driver_crossings": [row for row in report["edges"]
                                                   if row["kind"].startswith("pending-")],
                             "driver_writers": [row for row in report["writers"] if row.get("pending")],
                             "indirect_count": len(report["indirect_sites"]),
                             "code_pointer_count": len(report["indirect_candidates"])}
    rom = bytearray(b"\xff" * plan["constants"]["KOS_ROM_IMAGE_SIZE"])
    for address, value in pack_image.placed_rom_bytes(image, report, plan["constants"]).items():
        rom[address] = value
    return plan, symbols, rom, reservations


NEGATIVE_SWITCH = {
    "root-after-guard": (0x0A, True, "root bypasses switch guard"),
    "root-at-jp-hl": (0x1C, True, "root bypasses switch guard"),
    "direct-after-guard": (0x0A, False, "direct jump bypasses switch guard"),
    "direct-at-jp-hl": (0x1C, False, "direct jump bypasses switch guard"),
    "retired-cold-reset": (0, True, "_kos_cold_reset"),
}


def production_negatives(out, *, build=False):
    """Relink the review's same-size switch mutations and refuse exact causes."""
    plan = sr.read(out / "production/placement.json")
    objects = out / "production"
    base = objects / "vfs_nucleus_policy.asm"
    receipts = {}
    for case, (offset, root, reason) in NEGATIVE_SWITCH.items():
        target = out / "negatives" / case
        asm = target / base.name
        paths = [(target if name == base.stem else objects) / (name + ".rel") for name in plan["order"]]
        link = target / "probe.ihx"
        candidate = deepcopy(plan)
        alias = "_kos_cold_reset" if case == "retired-cold-reset" else "__review_entry"
        if root and offset:
            candidate["roots"].append({"symbol": alias, "context": "vfs"})
        if build:
            target.mkdir(parents=True)
            code = base.read_text()
            if root:
                code += f"\n\t.area _WINDOW\n\t.globl {alias}\n{alias} = _kos_vfs_dispatch + {offset:#x}\n"
            else:
                original = "\tcall\t_vfs_init\n\tjp\t00111$\n"
                sr.require(code.count(original) == 1, "review switch operand no longer uniquely identifies its case")
                code = code.replace(original, f"\tcall\t_vfs_init\n\tjp\t_kos_vfs_dispatch+{offset:#x}\n")
            asm.write_text(code)
            c1.native.run(out / "command.log", ["sdasz80", "-plosgff", "-o", str(asm.with_suffix(".rel")),
                                                str(asm)], target)
            modules = kp.read_objects(candidate, paths)
            c1.native.run(out / "command.log", ["sdldz80", "-n", "-m", "-w", "-i", str(link),
                                               *kp.link_flags(candidate, modules), *map(str, paths)], target)
        receipts[case] = expect_check_refusal(
            lambda: kp._verify_resolved(candidate, paths, link.with_suffix(".map"), link,
                                        production_image=True, pending=candidate["pending_graph"]), reason)

    paths = [objects / (name + ".rel") for name in plan["order"]]
    link = out / "production-layout.ihx"
    candidate = deepcopy(plan)
    root = next(row for row in candidate["roots"] if row["symbol"] == "kos_rt_vector_entry")
    root.pop("kind")
    root["contexts"] = [name for name in candidate["contexts"] if name != "working_child"]
    receipts["uncovered-child-entry"] = expect_check_refusal(
        lambda: kp._verify_resolved(candidate, paths, link.with_suffix(".map"), link,
                                    production_image=True, pending=candidate["pending_graph"]),
        "target root omits template execution contexts")
    declared = sr.read(c2.CONFIG)["kernel"]["profiles"]["production"]
    declared["contexts"]["working_child"]["map"]["8"] = plan["constants"]["KOS_SYSTEM_PAGE0"]
    receipts["incorrect-child-backing"] = expect_check_refusal(
        lambda: kp.resolve_contexts(declared, plan["zones"], plan["constants"]), "distinct working backing")
    candidate = deepcopy(plan)
    candidate["pending_graph"]["writers"].pop("ipc_asm:_CODE:0x40")
    receipts["unexpected-writer"] = expect_check_refusal(
        lambda: kp._verify_resolved(candidate, paths, link.with_suffix(".map"), link,
                                    production_image=True, pending=candidate["pending_graph"]),
        "unreviewed DAT/I/O writer")
    return receipts


def production_paths(out):
    plan, symbols, rom, reservations = production_layout(out)
    sim = c1.native.board_module(out)
    cpu = sim.Z80(bytes(rom), b"")
    page_size = plan["page"]
    def at(name):
        return symbols[name] & 65535

    def run(stop, bound, *, stack=None, allow_copy=False, observe=None):
        clock = cpu.tstates
        writes = []
        fetches = Counter()
        low = stack
        copy_base, copy_top = (at(name) for name in ("kos_driver_copy_stack", "kos_driver_copy_stack_top"))
        copy_low = copy_top
        copy_active = False
        for _ in range(bound):
            if cpu.pc == stop:
                break
            fetches[cpu.mapper.physical(cpu.pc) // page_size] += 1
            port = c1.native.dat_output(cpu)
            if port is not None:
                writes.append(port)
            if cpu.pc == at("copy_stack_active"):
                sr.require(allow_copy and not copy_active, "unexpected copy stack transition")
                copy_active = True
            if copy_active:
                sr.require(copy_base <= cpu.sp <= copy_top and
                           cpu.mapper.physical(cpu.sp - 1) // page_size == plan["zones"]["nucleus"]["pages"][1],
                           "lost the linked fixed copy-stack reservation")
                copy_low = min(copy_low, cpu.sp)
                if cpu.pc == at("copy_stack_restore"):
                    copy_active = False
            elif stack is not None and cpu.sp:
                sr.require(cpu.mapper.physical(cpu.sp - 1) // page_size == 255,
                           "lost common stack")
                low = min(low, cpu.sp)
            if observe:
                observe(cpu)
            cpu.step()
        else:
            raise ValueError(f"production probe stopped at {cpu.pc:#x}, expected {stop:#x}")
        sr.require(not copy_active, "returned before restoring the private copy stack")
        return {"t": cpu.tstates - clock, "writes": writes, "fetches": dict(fetches),
                "stack_bytes": stack - low if stack is not None else None,
                "copy_stack_bytes": copy_top - copy_low}

    reset = run(at("_kernel_boot_prepare"), 350000)
    prepare = run(at("_kernel_main"), 850000, stack=65536)
    expected = plan["contexts"]["system"]["pages"] + [2]
    sr.require(c1.native.hw(cpu) == c1.native.mirrors(cpu) == expected,
               "actual runtime seed differs from declaration")
    sr.require(cpu.rd(at("sr_system_ready")) == 1 and not cpu.iff1, "boot readiness or IFF mismatch")
    result = {"reset-to-pre-service": {"reset": reset, "prepare": prepare, "reservations": reservations}}

    def invoke(gate, selector, argument, stack, *, allow_copy=False):
        cpu.sp = stack - 2
        target = at("_kernel_main")
        cpu.wr(cpu.sp, target & 255)
        cpu.wr(cpu.sp + 1, target >> 8)
        cpu.pc = at(gate)
        cpu.a, cpu.de = selector, argument
        enabled = cpu.iff1, cpu.iff2
        timing = run(target, 200000, stack=stack, allow_copy=allow_copy)
        sr.require(cpu.sp == stack & 65535 and c1.native.hw(cpu) == c1.native.mirrors(cpu) == expected,
                   "admitted gate did not restore SP/DAT")
        sr.require((cpu.iff1, cpu.iff2) == enabled, "admitted gate did not restore IFF")
        return dict(timing, result=cpu.de, iff=bool(cpu.iff1))

    gate_top = at("kos_gate_stack_top")
    rt = invoke("_kos_service_invoke", 0xFE, 0, 65536)
    sr.require(rt["result"] == 0 and
               cpu.rd(plan["constants"]["KOS_RT_VECTOR"]) == 0xC3, "RT boot did not set the linked vector")
    cpu.wr(0x0100, 0)
    diag = invoke("_kos_service_invoke", 0x2A, 0x0100, gate_top)
    sr.require(diag["result"] == 0 and cpu.rd(at("_kos_syscall_result_a")) == 2,
               "diagnostic failed to refuse a mapper port")
    shallow = invoke("_kos_service_invoke", 0x2A, 0x0100, at("kos_gate_stack") + 100)
    sr.require(shallow["result"] == 0xFFFC and not shallow["writes"], "unsafe stack entered a CODE view")
    cpu.iff1 = cpu.iff2 = True
    enabled = invoke("_kos_service_invoke", 0x2A, 0x0100, gate_top)
    sr.require(enabled["iff"], "service activation changed enabled IFF")
    result["diagnostic-and-rt"] = {"rt_boot": rt, "diag_refusal": diag, "stack_refusal": shallow,
                                  "enabled": enabled}
    phase = invoke("_kos_vfs_invoke", 0xF8, 0, gate_top)
    sr.require(phase["result"] == 0 and phase["iff"], "VFS did not report bootstrap phase")
    request = at("kos_gate_stack") + 8
    for offset in range(16):
        cpu.wr(request + offset, 0)
    loader = invoke("_kos_vfs_invoke", 0xFB, request, gate_top)
    sr.require(loader["result"] == 0xFFFE, "null loader request was not refused")
    romfs = invoke("_kos_romfs_invoke", 0, 0, gate_top, allow_copy=True)
    sr.require(romfs["result"] != 0 and 0 < romfs["copy_stack_bytes"] <= 18,
               "ROMFS did not refuse the empty recovery store through the fixed copy stack")
    recovery = romfspack.build_image([(b"probe", romfspack.FLAG_DATA, b"mapped recovery")], romfspack.load_geometry())
    store = plan["constants"]["KOS_ROMFS_FIRST_PAGE"] * page_size
    cpu.phys[store:store + len(recovery)] = recovery
    recovery_ready = invoke("_kos_romfs_invoke", 0, 0, gate_top, allow_copy=True)
    sr.require(recovery_ready["result"] == 0 and recovery_ready["copy_stack_bytes"] > 0,
               "ROMFS did not publish a validated, nonempty recovery store")
    notify = invoke("_kos_service_invoke", 0x0D, 0x0120, gate_top)
    sr.require(notify["result"] == 0 and cpu.rd(at("_kos_syscall_result_a")) != 0,
               "unowned event request was not refused")
    persona = invoke("_kos_service_invoke", 0x0F, 0, gate_top)
    sr.require(persona["result"] == 0 and cpu.rd(at("_kos_syscall_result_a")) != 0,
               "invalid personality request did not use returning refusal")
    event_return = invoke("_kos_event_return", 0, 0, gate_top)
    sr.require(cpu.rd(at("_kos_syscall_result_a")) == 2,
               "event return accepted an unowned delivery")
    pc, sp, iff = cpu.pc, cpu.sp, bool(cpu.iff1)
    cpu.nmi_pending = True
    cpu.step()
    nmi = run(pc, 32, stack=sp or 65536)
    sr.require(cpu.sp == sp and bool(cpu.iff1) == iff and not nmi["writes"] and
               c1.native.hw(cpu) == c1.native.mirrors(cpu) == expected,
               "linked idle NMI did not return in the interrupted mapping")
    result["nucleus-service-routes"] = {"phase": phase, "loader": loader, "romfs": romfs,
                                       "recovery_ready": recovery_ready,
                                       "notify": notify, "personality": persona, "idle_nmi": nmi,
                                       "event_return": event_return}
    def ipc_ingress(buffer, length, *, full=False):
        block = 0x0140
        depth = at("sr_code_depth")
        cpu.wr(depth, plan["constants"]["SR_CODE_CAPACITY"] if full else 0)
        enabled = cpu.iff1, cpu.iff2
        args = bytearray(44)
        args[0] = 1
        args[10 + 2] = 0xA5
        args[4:8] = struct.pack("<HH", buffer, length)
        for i, value in enumerate(args):
            cpu.wr(block + i, value)
        cpu.sp = gate_top - 4
        target = at("_kernel_main")
        for i, value in enumerate(struct.pack("<HBB", target, 0, 0)):
            cpu.wr(cpu.sp + i, value)
        cpu.hl = block
        cpu.pc = at("_ipc_syscall_call_object")
        timing = run(target, 10000, stack=gate_top)
        sr.require(cpu.sp == gate_top and (cpu.iff1, cpu.iff2) == enabled and
                   c1.native.hw(cpu) == c1.native.mirrors(cpu) == expected,
                   "IPC capture or dispatch changed the returning scope")
        sr.require(cpu.rd(depth) == (plan["constants"]["SR_CODE_CAPACITY"] if full else 0) and
                   cpu.rd(at("_ipc_desc_live")) == 0,
                   "IPC capture leaked the descriptor or CODE frame")
        cpu.wr(depth, 0)
        status = cpu.rd(block + 42) | cpu.rd(block + 43) << 8
        sr.require(cpu.de == status, "IPC failed to publish the transport status")
        return dict(timing, status=status, frame_desc=cpu.rd(block + 12))

    ingress = {}
    for name, enabled in (("enabled", True), ("pre_disabled", False)):
        cpu.iff1 = cpu.iff2 = enabled
        captured = ipc_ingress(0x0180, 20)
        invalid = ipc_ingress(0xFFFF, 20)
        blocked = ipc_ingress(0x0180, 20, full=True)
        sr.require(captured["status"] == 0xFFFE and captured["frame_desc"] == 0 and captured["writes"],
                   "valid ingress failed to publish its capture before unknown-endpoint refusal")
        sr.require(invalid["status"] == 0xFFFE and invalid["frame_desc"] == 0xA5 and invalid["writes"],
                   "invalid descriptor changed IPC frame state")
        sr.require(blocked["status"] == 0xFFFA and blocked["frame_desc"] == 0xA5 and not blocked["writes"],
                   "full CODE activation changed frame or mapper before admission")
        ingress[name] = {"captured": captured, "invalid": invalid, "full": blocked}
    result["ipc-ingress-capture"] = ingress
    result["romfs-exe-launch"] = romfs_exe_case(out, plan, symbols, rom, sim)
    return result


def romfs_exe_case(out, plan, symbols, rom, sim):
    """Run the actual ROMFS, VFS, EXEC, RST30 and exit route with a segment."""
    def at(name):
        return symbols[name] & 65535

    # SYS_EXIT with status 1ABCh via the actual copied child RST 30h vector.
    primary = bytes.fromhex("af 21 06 01 f7 76 bc 1a")
    segment = b"KEX2 mapped payload"
    header_fields = exepack.base_fields()
    row = exepack.base_segment_row()
    table_at = exepack.HEADER_SIZE + len(primary)
    row.update(image_size=len(segment), payload_offset=table_at + 16)
    header_fields.update(image_size=len(primary), segment_count=1, total_segment_pages=1,
                         segment_table_offset=table_at, file_size=row["payload_offset"] + len(segment))
    header = exepack.build_header(header_fields)
    table = exepack.build_segment_row(row)
    data = header + primary + table + segment
    exepack.validate_image(data)
    recovery = romfspack.build_image([(b"probe.exe", romfspack.FLAG_EXE, data)], romfspack.load_geometry())
    page = plan["page"]
    store = plan["constants"]["KOS_ROMFS_FIRST_PAGE"] * page
    image = bytearray(rom)
    image[store:store + len(recovery)] = recovery
    cpu = sim.Z80(bytes(image), b"")
    end = at("_early_console_init")
    report = sr.read(out / "production-audit.json")
    pending = report["areas"]["process_exec:_WINDOW_DATA"][0]
    listing = (out / "production/process_exec.lst").read_text()
    locals_at = {name: pending + int(re.search(r"^\s*([0-9A-F]{8})\s+\d+\s+_" + name + r":", listing,
                                               re.MULTILINE)[1], 16)
                 for name in ("exe_pending_header", "exe_pending_segments")}
    loader = plan["zones"]["loader"]["pages"]
    vfs = plan["zones"]["vfs"]["pages"]

    def placed(address, pages):
        return pages[address // page - 3] * page + address % page

    def read_word(address):
        return cpu.rd(address) | cpu.rd(address + 1) << 8

    copies = {}
    child = {}

    def step_to(target, *, observe=False):
        started = cpu.tstates
        stack_ranges = {"boot": (plan["constants"]["KOS_IRQ_STACK_TOP"], 65536),
                        "syscall": (at("kos_gate_stack"), at("kos_gate_stack_top")),
                        "copy": (at("kos_driver_copy_stack"), at("kos_driver_copy_stack_top")),
                        "child": (header_fields["stack_top"] - header_fields["stack_size"],
                                  header_fields["stack_top"])}
        usage = dict.fromkeys(stack_ranges, 0)
        for _ in range(1500000):
            if cpu.pc == target:
                return {"t": cpu.tstates - started, "stack_bytes": usage}
            if observe:
                sp = cpu.sp or 65536
                for role, (bottom, top) in stack_ranges.items():
                    if bottom <= sp <= top:
                        usage[role] = max(usage[role], top - sp)
                        break
                else:
                    raise ValueError(f"EXE path escaped linked stack reservations at SP={sp:#x}")
            if observe and cpu.pc == at("_kos_driver_copy"):
                page_list, dest, width = (read_word(cpu.sp + n) for n in (2, 4, 6))
                backing = (cpu.rd(page_list + dest // page) if page_list else
                           cpu.mapper.physical(dest) // page)
                copies[dest, width] = backing * page + dest % page
            if observe and cpu.pc == 0x0100 and not child:
                physical = cpu.mapper.physical(0) // page
                sr.require(physical != plan["constants"]["KOS_SYSTEM_PAGE0"],
                           "child did not establish a distinct page zero")
                for vector, symbol in ((0x28, "kos_view_entry"), (0x30, "kos_syscall_entry"),
                                       (0x66, "kos_rt_vector_entry")):
                    sr.require(cpu.rd(vector) == 0xC3 and read_word(vector + 1) == at(symbol),
                               "copied child vector differs from linked target")
                child["page_zero"] = physical
                cpu.nmi_pending = True
            sr.require(cpu.pc != at("_panic"), f"legal EXE path panicked at message {cpu.hl:#x}")
            cpu.step()
        raise ValueError(f"legal EXE path did not reach {target:#x}, PC={cpu.pc:#x}")

    def call(symbol, a=0, hl=0, de=0, *, observe=False):
        cpu.sp = 65534
        cpu.wr(cpu.sp, end & 255)
        cpu.wr(cpu.sp + 1, end >> 8)
        cpu.a, cpu.hl, cpu.de, cpu.pc = a, hl, de, at(symbol)
        timing = step_to(end, observe=observe)
        sr.require(cpu.sp == 0, f"{symbol}: launcher stack not restored ({cpu.sp:#x})")
        return timing

    step_to(at("_kernel_main"))
    call("_kos_event_init")
    call("_kos_service_invoke", 0xFE)
    call("_kos_vfs_invoke", 0xFE)
    sr.require(cpu.de == 0, "ROMFS EXE fixture could not initialize VFS")
    controls = ((locals_at["exe_pending_header"], header), (locals_at["exe_pending_segments"], table))
    untouched = {address: bytes(cpu.phys[placed(address, loader):placed(address, loader) + len(value)])
                 for address, value in controls}
    request = at("kos_gate_stack") + 8
    file = request + 16
    metadata = struct.pack("<IIH", romfspack.HEADER_SIZE + romfspack.ENTRY_SIZE, len(data), romfspack.FLAG_EXE)
    for i, value in enumerate(struct.pack("<HHHHIHH", 0, 0, file, 0, 0, controls[0][0], len(header)) + metadata):
        cpu.wr(request + i, value)
    call("_kos_romfs_invoke", 3, de=request)
    sr.require(cpu.de == 0xFFFE, "raw unmapped window destination was accepted")
    for i, value in enumerate(b"/system/probe.exe\0"):
        cpu.wr(0x0160 + i, value)
    prior = c1.native.hw(cpu)
    prior_iff = cpu.iff1, cpu.iff2
    timing = call("_process_exec", hl=0x0160, de=0x0180, observe=True)
    sr.require(cpu.de == 0 and read_word(0x0180) == 0x1ABC and child,
               f"legal EXE did not launch and exit through its gate: {cpu.de:#x}")
    final = c1.native.hw(cpu)
    sr.require(final[:8] == prior[:8] and final[-1] == prior[-1] and final == c1.native.mirrors(cpu) and
               (cpu.iff1, cpu.iff2) == prior_iff and cpu.rd(plan["constants"]["KOS_DAT_CACHED"] + 1) == 0,
               f"EXE exit did not restore system map/IFF or invalidate child cache: {prior} -> {final}")
    for address, owned in controls:
        dest = placed(address, vfs)
        sr.require(copies.get((address, len(owned))) == dest and bytes(cpu.phys[dest:dest + len(owned)]) == owned,
                   "ROMFS EXE metadata did not land in the original VFS backing")
        other = placed(address, loader)
        sr.require(bytes(cpu.phys[other:other + len(owned)]) == untouched[address],
                   "ROMFS EXE metadata overwrote displaced loader backing")
    blob = next((dest for (_, width), dest in copies.items() if width == len(segment)), None)
    sr.require(blob is not None and bytes(cpu.phys[blob:blob + len(segment)]) == segment,
               "ROMFS EXE segment did not land in allocated object storage")
    return dict(timing, status=read_word(0x0180), child=child,
                metadata=[copies[address, len(value)] for address, value in controls], segment=blob)


def replay(out):
    plan = kp.load_plan(c2.CONFIG, PROFILE)
    objects = out / "objects"
    sr.require(plan == sr.read(objects / "placement.json"), "stale nucleus plan")
    checked = kp.verify_link(plan, [objects / (name + ".rel") for name in plan["order"]],
                             objects / "fixture.map", objects / "fixture.ihx")
    sr.require(checked == sr.read(objects / "fixture.checked.json"), "stale checked nucleus report")
    fx = c2.CheckedFixture(out, checked)
    mandatory = sr.read(SPEC)["cases"]
    production = production_paths(out)
    production["production-link-refusals"] = production_negatives(out)
    sr.require_cases(mandatory, tuple(CASES) + tuple(production))
    return {name: {"status": "pass", **(production[name] if name in production else CASES[name](fx))}
            for name in mandatory}


def build(output):
    home = output / STAGE
    sr.require(not home.is_symlink(), "symlinked nucleus output")
    home.mkdir(exist_ok=True)
    out = home / ("build-" + uuid.uuid4().hex)
    out.mkdir()
    objects, log = out / "objects", out / "command.log"
    source, tools = sr.identity(), c1.tool_pins()
    c1.native.run(log, ["make", "KOS_JOBS=1", f"NUCLEUS_BOOT_OBJDIR={objects}",
                        f"SYSTEM_DIR={out / 'production'}",
                        f"RESIDENCY_OBJDIR={out / 'native-plan'}", f"BUILD={out / 'store-plan'}",
                        "residency-nucleus-boot", "residency-production-objects"], sr.ROOT, timeout=900)
    production_layout(out, build=True)
    production_negatives(out, build=True)
    c1.native.run(log, ["cc", "-O2", "-Wall", "-Wextra", "-shared", "-fPIC", "-o",
                        str(out / "libz80core.so"), "tests/simcore/z80core.c"], sr.ROOT)
    results = replay(out)
    sr.require_identity(source, sr.identity())
    receipt = out / "RECEIPT.json"
    sr.write(receipt, {"stage": STAGE, "source": source, "tools": tools, "cases": list(results),
                       "results": results, "artifacts": sr.artifact_rows(out)})
    sr.write(home / "LATEST.json", {"build": out.name, "sha256": sr.digest(receipt)})
    return {"stage": STAGE, "status": "pass", "build": str(out), "cases": len(results)}


def verify(output):
    home = output / STAGE
    sr.require(not home.is_symlink(), "symlinked nucleus output")
    latest = sr.read(home / "LATEST.json")
    out = home / latest["build"]
    sr.require(not out.is_symlink() and out.resolve().parent == home.resolve(), "invalid nucleus build owner")
    receipt_path = out / "RECEIPT.json"
    sr.require(latest["sha256"] == sr.digest(receipt_path), "stale nucleus receipt")
    receipt = sr.read(receipt_path)
    sr.require(receipt["stage"] == STAGE, "wrong nucleus stage")
    sr.require_identity(receipt["source"], sr.identity())
    sr.require(receipt["tools"] == c1.tool_pins(), "stale nucleus toolchain")
    mandatory = tuple(sr.read(SPEC)["cases"])
    sr.require_cases(receipt["cases"], mandatory)
    sr.require_cases(list(receipt["results"]), mandatory)
    plan = kp.load_plan(c2.CONFIG, PROFILE)
    c2.artifact_check(out, receipt["artifacts"], plan)
    production = kp.load_plan(c2.CONFIG, "production")
    required = {"objects/bootstrap.inc", "production-layout.ihx", "production-layout.map",
                "production/placement.json", "production/bootstrap.inc", "production-audit.json"}
    required.update(f"production/{name}.{suffix}" for name in production["order"]
                    for suffix in ("rel", "lst"))
    required.update(f"negatives/{case}/{name}" for case in NEGATIVE_SWITCH
                    for name in ("probe.map", "probe.ihx", "vfs_nucleus_policy.rel", "vfs_nucleus_policy.lst"))
    sr.require(required <= {row["path"] for row in receipt["artifacts"]},
               "incomplete linked nucleus evidence")
    results = replay(out)
    sr.require(kp.dump(results) == kp.dump(receipt["results"]), "independent nucleus replay differs")
    return {"stage": STAGE, "status": "pass", "build": str(out), "cases": len(results)}
