"""Build and replay the production image's checked driver composition."""
from collections import Counter
from copy import deepcopy
from pathlib import Path
import re
import struct
import uuid

from tests import residency_p3_c1 as c1, residency_f4a as native, system_residency as sr
from tools import kernelplace as kp, modpack, pack_image, romfspack

STAGE = "p3-c4"
SPEC = sr.ROOT / "tests/target/residency/p3_c4.json"
ASM = SPEC.with_suffix(".asm")


def refusal(action, text):
    try:
        action()
    except (kp.PlacementError, pack_image.LayoutError, modpack.ModError) as error:
        sr.require(text in str(error), str(error))
        return str(error)
    raise ValueError(f"accepted negative case: {text}")


class Probe:
    def __init__(self, out, plan, report, *, invalid_dependency=False):
        sim = native.board_module(out)
        _, self.symbols = kp.mapcheck.parse_map((out / "kernel" / "konaos.map").read_text())
        _, fixture = kp.mapcheck.parse_map((out / "probe.map").read_text())
        self.symbols.update(fixture)
        geometry = plan["constants"]
        rom = bytearray((out / "kernel" / "konaos.bin").read_bytes())
        overlay = kp.ihx.parse_ihx((out / "probe.ihx").read_text(), top=0x100000)
        for address, value in overlay.items():
            window = "common" if address <= 0xFFFF else "driver_small"
            slots, pages = (report["rom_load"][window][key] for key in ("slots", "pages"))
            slot, offset = divmod(address & 65535, plan["page"])
            target = pages[slots.index(slot)] * plan["page"] + offset
            sr.require(rom[target] == 0xFF, "probe would replace an emitted production byte")
            rom[target] = value
        store_geometry = romfspack.load_geometry(kp.MEMORY)
        store = (out / "system" / "recovery.romfs").read_bytes()
        at = geometry["KOS_ROMFS_FIRST_PAGE"] * plan["page"]
        sr.require(rom[at:at + len(store)] == store, "normal image and recovery store differ")
        pack_image.check_driver_store(store, report, kp.MEMORY)
        _, entries = romfspack.parse_image(store, store_geometry)
        files = [(row["name"].encode("ascii"), row["flags"], row["payload"]) for row in entries]
        modules = {name: byte for name, flags, byte in files if flags == romfspack.FLAG_MOD}
        for name, record in modules.items():
            modpack.parse_bound(record, name.decode("ascii"))
        stale = list(files)
        index = next(i for i, (name, _, _) in enumerate(stale) if name == b"sio.mod")
        name, kind, blob = stale[index]
        stale[index] = name, kind, blob[:8] + bytes([blob[8] ^ 1]) + blob[9:]
        self.bad_store = refusal(lambda: pack_image.check_driver_store(
            romfspack.build_image(stale, store_geometry), report, kp.MEMORY), "do not match the checked linked image")
        if invalid_dependency:
            # Exercise runtime validation directly by placing a well-formed record whose
            # dependency number instead names the already installed SERIAL endpoint.
            index = next(i for i, (name, _, _) in enumerate(files) if name == b"hid.mod")
            name, kind, record = files[index]
            field = modpack.HEADER_SIZE + record[4] * modpack.ENDPOINT_SIZE + 2
            number = report["drivers"]["sio"]["endpoints"][0]["number"]
            files[index] = name, kind, record[:field] + struct.pack("<H", number) + record[field + 2:]
            store = romfspack.build_image(files, store_geometry)
            rom[at:at + len(store)] = store
        self.board = z = sim.Z80(bytes(rom), b"")
        z.ioc_peer = sim.IocCommandPeer(fs2_files={"HELLO.TXT": b"hello"}, level=0x4C, hid_bytes=b"Kona")
        z.vdp_peer = sim.V9958Peer()
        self.plan = plan
        self.drivers = report["drivers"]
        self.state = plan["zones"]["driver_state"]["pages"][0]
        self.home = plan["contexts"]["system"]["pages"] + [2]
        self.packet = self.addr("kos_gate_stack") + 8
        self.gate_stack = self.addr("kos_gate_stack_top")

    def addr(self, name):
        return self.symbols[name] & 65535

    def get(self, name, width=1):
        address = self.addr(name)
        return bytes(self.board.rd(address + i) for i in range(width))

    def put(self, address, values):
        for offset, value in enumerate(values):
            self.board.wr(address + offset, value)

    def run(self, stop, *, hook=None, step_limit=900000):
        z = self.board
        start = z.tstates
        masks = writes = 0
        dat = Counter()
        pages = set()
        low = {}
        vdp_low = self.addr("_v9958_alt_stack")
        vdp_high = self.addr("_v9958_alt_stack_top")
        for _ in range(step_limit):
            if z.pc == stop:
                return {"t": z.tstates - start, "a": z.a, "de": z.de, "hl": z.hl, "iff": bool(z.iff1),
                        "masked_t": masks, "dat": {f"{k[0]}:{k[1]}": v for k, v in sorted(dat.items())},
                        "dat_writes": writes, "fetch_pages": sorted(pages), "stack_bytes": low}
            pages.add(z.mapper.physical(z.pc) >> 13)
            port = native.dat_output(z)
            if port is not None:
                dat[port] += 1
                writes += 1
            reservations = (("copy", self.addr("kos_driver_copy_stack"), self.addr("kos_driver_copy_stack_top"), 0x82),
                            ("driver", 0x5D00, 0x5F00, 0x82), ("isr", 0x5F00, 0x6000, 0x82),
                            ("boot", self.addr("kos_system_stack_bottom"), 65536, 0xFF),
                            ("gate", self.addr("kos_gate_stack"), self.gate_stack, 0xFF),
                            ("vdp", vdp_low, vdp_high, self.state))
            sp = z.sp or 65536
            for label, bottom, top, page in reservations:
                if bottom < sp <= top and z.mapper.physical(sp - 1) >> 13 == page:
                    low[label] = max(low.get(label, 0), top - sp)
                    break
            if hook:
                hook(z)
            before, enabled = z.tstates, z.iff1
            z.step()
            masks += z.tstates - before if not enabled else 0
            sr.require(not z.halted, f"probe halted at {z.pc:#06x}")
        raise ValueError(f"probe timed out at {z.pc:#06x}, expected {stop:#06x}")

    def call(self, name, *, sp=0, args=b"", expected=None, hook=None, iff_after=None):
        z = self.board
        before = native.hw(z) if expected is None else expected
        iff = (z.iff1, z.iff2) if iff_after is None else (iff_after, iff_after)
        stop = self.addr("p3_c4_stop")
        z.sp = (sp - 2 - len(args)) & 65535
        self.put(z.sp, struct.pack("<H", stop) + args)
        z.pc = self.addr(name)
        result = self.run(stop, hook=hook)
        sr.require(z.sp == sp and native.hw(z) == before and native.mirrors(z) == before and
                   (z.iff1, z.iff2) == iff, f"{name}: did not restore SP/DAT/IFF")
        return result

    def dispatch(self, driver, operation, *, arg0=0, arg1=0, payload=b"", hook=None):
        z = self.board
        z.a = self.drivers[driver]["endpoints"][0]["number"]
        z.de = self.packet
        request = struct.pack("<BBBBH", operation, 0, 255, arg0, arg1) + payload.ljust(24, b"\0") + b"\x55\xaa"
        self.put(self.packet, request)
        result = self.call("_ipc_nucleus_call", sp=self.gate_stack, hook=hook)
        reply = bytes(z.rd(self.packet + i) for i in range(32))
        sr.require(int.from_bytes(reply[30:32], "little") == result["de"], "IPC status differs from result")
        return result, reply

    def mapped(self):
        z = self.board
        result = self.run(self.addr("_kernel_main"))
        sr.require(self.get("sr_system_ready") == b"\1" and native.hw(z) == native.mirrors(z) == self.home,
                   "reset did not publish canonical prepared state")
        result["owner_pages"] = [128 + i for i, value in enumerate(self.get("_kos_page_owner", 128)) if value]
        return result


def replay(out, plan, checked):
    fx = Probe(out, plan, checked)
    z = fx.board
    result = {"boot-preparation": fx.mapped()}
    fx.call("_kos_event_init")
    z.a = 0xFE
    z.de = 0
    fx.call("_kos_service_invoke")
    fx.call("_irq_init", iff_after=True)
    limit = fx.addr("_irq_kernel_code_end")
    boundary = {}
    for target in (fx.addr("___sdcc_call_iy"), limit - 1, limit):
        z.a, z.de = 4, target
        admitted = fx.call("_irq_claim", args=bytes(2))
        expected = 0xFFFF if target == limit else 0
        sr.require(admitted["de"] == expected, "IRQ range differs from the linked CODE limit")
        if expected == 0:
            z.a = 4
            fx.call("_irq_release")
        boundary[target] = admitted["de"]
    result["fixed-handler-range"] = boundary
    nmi = {"requested": False, "taken": False}
    font = plan["zones"]["driver_font"]["pages"][0]

    def observe_boot(cpu):
        if cpu.mapper.entries[0] == font and not nmi["requested"]:
            cpu.nmi_pending = True
            nmi["requested"] = True
        if cpu.pc == 0x66 and cpu.mapper.entries[0] == font:
            nmi["taken"] = True

    startup = fx.call("_kernel_boot_drivers", hook=observe_boot)
    sr.require(startup["a"] == 0 and fx.get("_endpoint_count") == b"\x0b", "ROMFS driver initialization failed")
    sr.require(nmi["requested"] and nmi["taken"], "NMI did not execute the font-page vector")
    result["recovery-binding-and-install"] = startup
    result["mixed-recovery-refusal"] = fx.bad_store
    bad = Probe(out, plan, checked, invalid_dependency=True)
    bad.mapped()
    bad.call("_kos_event_init")
    bad.board.a, bad.board.de = 0xFE, 0
    bad.call("_kos_service_invoke")
    bad.call("_irq_init", iff_after=True)
    invalid = bad.call("_kernel_boot_drivers")
    sr.require(invalid["a"] != 0 and bad.get("_endpoint_count") == b"\x05",
               "driver loader accepted a dependency with the wrong installed provider")
    result["wrong-runtime-dependency"] = invalid
    calls = {}
    for name, op in (("sio", 5), ("ioc", 0xFF), ("hid", 0xFF), ("v9958", 0xFF),
                     ("console-v9958-hid", 7), ("iocfat", 0xFF)):
        calls[name] = fx.dispatch(name, op)[0]
    result["driver-dispatch"] = calls

    before, reply = fx.dispatch("ioc", 0, arg0=1, arg1=5, payload=b"first")
    pointer = int.from_bytes(reply[6:8], "little")
    address = fx.state * 8192 + (pointer & 8191)
    snapshot = bytes(z.phys[address:address + 29])
    sr.require(before["de"] == 0 and snapshot[3:8] == b"first", "IOC reply did not use canonical DATA")
    fx.dispatch("console-v9958-hid", 7)
    sr.require(bytes(z.phys[address:address + 29]) == snapshot, "CODE change altered the owned IOC reply")
    after, reply = fx.dispatch("ioc", 0, arg0=1, arg1=6, payload=b"second")
    sr.require(after["de"] == 0 and int.from_bytes(reply[6:8], "little") == pointer and
               bytes(z.phys[address + 3:address + 9]) == b"second", "IOC failed to reuse canonical storage")
    result["canonical-nested-ioc"] = {"first": before, "second": after, "pointer": pointer}

    depth = fx.addr("sr_data6_depth")
    z.wr(depth, plan["constants"]["SR_DATA6_CAPACITY"])
    frames = fx.get("sr_code_frames", 44)
    tops = fx.get("sr_code_depth", 7)
    state = bytes(z.phys[fx.state * 8192:(fx.state + 1) * 8192])
    extension = plan["zones"]["driver_extension"]["pages"][0] * 8192
    extra = bytes(z.phys[extension:extension + 8192])
    z.hl = fx.drivers["iocfat"]["binding"]
    denied = fx.call("_ipc_sr_enter", sp=fx.gate_stack)
    sr.require(denied["de"] & 0xFF == 0x86 and denied["dat_writes"] == 0 and
               fx.get("sr_code_frames", 44) == frames and fx.get("sr_code_depth", 7) == tops and
               bytes(z.phys[extension:extension + 8192]) == extra and
               bytes(z.phys[fx.state * 8192:(fx.state + 1) * 8192]) == state,
               "second-DATA refusal modified the prior state")
    z.wr(depth, 0)
    result["second-data-refusal"] = denied

    z.hl = fx.drivers["v9958"]["binding"]
    view = checked["providers"]["driver_ui"]["code"]["pages"]
    expected = fx.home.copy()
    expected[3:6] = [*view, fx.state]
    admitted = fx.call("_ipc_sr_enter", sp=fx.gate_stack, expected=expected)
    sp = fx.addr("_v9958_alt_stack_top")
    old_tops = fx.get("sr_code_depth", 7)
    old_primary = fx.get("sr_data5_frames", 4)
    root_frame = fx.get("sr_code_frames", 4)
    sr.require(admitted["de"] & 255 == 1 and admitted["hl"] == fx.home[3] | fx.home[4] << 8 and
               admitted["de"] >> 8 == fx.home[5] and old_tops[:3] == bytes([1, 1, 0]) and
               root_frame[2] == fx.drivers["v9958"]["binding"] & 255 and root_frame[3] == 0,
               "initial private driver activation did not retain its identity and actual predecessor")
    z.hl = fx.drivers["iocfat"]["binding"]
    unsafe = fx.call("_ipc_sr_enter", sp=sp)
    sr.require(unsafe["de"] & 255 == 0x80 + plan["constants"]["SR_EBUSY"] and unsafe["dat_writes"] == 0,
               "conservative DATA-window stack restriction did not refuse a DATA6 addition")
    # The current contract refuses even a DATA6-only addition from VDP's
    # DATA5 stack. Probe a genuine conflict separately on the prior DATA6 page.
    live_sp = 0xDF00
    live_page = z.mapper.physical(live_sp - 2) // 8192
    displaced = extension // 8192
    sr.require(live_page == expected[6] and live_page != displaced,
               "stack probe did not begin on the actual displaced DATA6 page")
    stop = fx.addr("p3_c4_stop")
    live_return = []

    def check_live_word(cpu):
        if cpu.pc == fx.addr("_ipc_sr_enter"):
            sr.require(cpu.sp == live_sp - 2 and cpu.rd(cpu.sp) | cpu.rd(cpu.sp + 1) << 8 == stop and
                       cpu.mapper.physical(cpu.sp) // 8192 == live_page,
                       "the live return would not be displaced by DATA6 admission")
            live_return.append(cpu.sp)

    frames = fx.get("sr_code_frames", 44)
    owned = bytes(z.phys[extension:extension + 8192])
    page_start = live_page * 8192
    touched = z.mapper.physical(live_sp - 2 - 4)  # Return, prior CODE pair and DATA5/AF.
    end = z.mapper.physical(live_sp)
    guard = (bytes(z.phys[page_start:touched]), bytes(z.phys[end:page_start + 8192]))
    z.hl = fx.drivers["iocfat"]["binding"]
    overlap = fx.call("_ipc_sr_enter", sp=live_sp, hook=check_live_word)
    sr.require(live_return == [live_sp - 2] and overlap["de"] & 255 == 0x80 + plan["constants"]["SR_EBUSY"] and
               overlap["dat_writes"] == 0 and
               fx.get("sr_code_depth", 7) == old_tops and fx.get("sr_code_frames", 44) == frames and
               bytes(z.phys[extension:extension + 8192]) == owned and
               (bytes(z.phys[page_start:touched]), bytes(z.phys[end:page_start + 8192])) == guard,
               "a genuine DATA6 stack conflict changed activation, backing or its stack guard")
    result["live-stack-overlap-refusal"] = {"call": overlap, "stack": live_sp,
                                             "live_page": live_page, "requested_page": displaced,
                                             "unchanged_map": native.hw(z)}
    small = checked["providers"]["driver_small"]["code"]["pages"]
    nested_map = expected.copy()
    nested_map[3:5] = small
    z.hl = fx.drivers["sio"]["binding"]
    nested = fx.call("_ipc_sr_enter", sp=sp, expected=nested_map)
    nested_frame = fx.get("sr_code_frames", 8)[4:]
    sr.require(nested["de"] & 255 == 0 and nested["dat_writes"] == 2 and
               nested["hl"] == view[0] | view[1] << 8 and fx.get("sr_data5_frames", 4) == old_primary and
               fx.get("sr_code_depth", 3) == bytes([2, 1, 0]) and
               nested_frame[2] == fx.drivers["sio"]["binding"] & 255 and nested_frame[3] == old_tops[3],
               "nested private-stack transition changed DATA or lost CODE identity")
    z.hl, z.de = nested["hl"], nested["de"]
    restored = fx.call("_ipc_sr_leave", sp=sp, expected=expected)
    sr.require(restored["dat_writes"] == 2 and fx.get("sr_code_depth", 7) == old_tops and
               fx.get("sr_code_frames", 4) == root_frame, "nested leave did not restore its predecessor")
    result["private-nested-activation"] = {"entry": nested, "leave": restored, "unsafe": unsafe}
    z.hl, z.de = fx.packet, 0x100
    fx.put(fx.packet, [font, fx.state])
    copy = fx.call("_kos_driver_copy", sp=fx.addr("_v9958_alt_stack_top"),
                   args=struct.pack("<HHH", fx.packet + 1, 8192 - 4, 4))
    sr.require(bytes(z.phys[(fx.state + 1) * 8192 - 4:(fx.state + 1) * 8192]) ==
               bytes(z.phys[font * 8192 + 0x100:font * 8192 + 0x104]) and copy["stack_bytes"].get("copy", 0),
               "preserving copy lost its backing or private stack")
    z.hl, z.de = admitted["hl"], admitted["de"]
    fx.call("_ipc_sr_leave", sp=fx.gate_stack, expected=fx.home)
    result["private-copy-and-stack"] = copy

    z.hl = fx.drivers["iocfat"]["binding"]
    dual_map = fx.home.copy()
    dual_map[3:7] = [*checked["providers"]["driver_file"]["code"]["pages"], fx.state, extension // 8192]
    both = fx.call("_ipc_sr_enter", sp=fx.gate_stack, expected=dual_map)
    sr.require(both["de"] & 255 == 3 and fx.get("sr_code_depth", 3) == bytes([1, 1, 1]),
               "dual admission did not publish both canonical views")
    # A nonreturning caller discards its invocation token on a stable stack.
    abandoned = fx.call("sr_full_reset", sp=fx.gate_stack, expected=fx.home)
    sr.require(fx.get("sr_code_depth", 7) == bytes(7), "unwind did not retire the abandoned activation")
    result["abandoned-token-unwind"] = {"admission": both, "unwind": abandoned}

    table = plan["constants"]["KOS_IRQ_VECTOR_BASE"]
    vector = next(index for index in range(0, 256, 2)
                  if z.rd(table + index) | (z.rd(table + index + 1) << 8) == fx.addr("irq_ctc2_stub"))
    def interrupt_driver(foreground, operation, vector, symbol, handler_pages):
        gap = fx.addr("sr_map_code3_out")
        phase = {}

        def interrupt(cpu):
            if cpu.pc == gap and "before" not in phase:
                phase["before"] = native.hw(cpu), native.mirrors(cpu)
                cpu.assert_int(vector)
            if cpu.pc == fx.addr(symbol):
                phase["handler"] = native.hw(cpu)[3:7], native.mirrors(cpu)[3:7]
            if cpu.pc == gap and "handler" in phase and "restored" not in phase:
                phase["restored"] = native.hw(cpu), native.mirrors(cpu)

        z.iff1 = z.iff2 = True
        invocation = fx.dispatch(foreground, operation, hook=interrupt)[0]
        hardware, mirror = phase["before"]
        sr.require(hardware[3] != mirror[3] and mirror[3] != handler_pages[0] and
                   phase["handler"] == (handler_pages, handler_pages) and phase["restored"] == phase["before"],
                   "IRQ failed to force its backing or restore an interrupted real/mirror discrepancy")
        return {"invocation": invocation, "phase": phase}

    timer_irq = interrupt_driver("v9958", 0xFF, vector, "_timer_irq_handler", [*small, fx.state, fx.home[6]])
    claim, _ = fx.dispatch("v9958", 0xFE)
    sr.require(claim["de"] == 0, "VDP failed to publish its prepared IRQ claim")
    vdp_irq = interrupt_driver("sio", 5, 0xFF, "_v9958_vblank_irq", [*view, fx.state, fx.home[6]])
    release, _ = fx.dispatch("v9958", 0xFF, arg1=1)
    sr.require(release["de"] == 0, "VDP did not release its IRQ claim")
    result["irq-nmi-restoration"] = {"timer": timer_irq, "vdp": vdp_irq, "nmi": nmi}

    code_only = {}
    ceiling = sr.read(SPEC)["code_ceiling"]
    mapped_byte = small[1] * 8192
    previous = z.phys[mapped_byte]
    z.phys[mapped_byte] = 0xA1
    for name, enabled, wrap in (("enabled", True, False), ("pre-disabled", False, False),
                                ("generation-wrap", True, True)):
        z.iff1 = z.iff2 = enabled
        if wrap:
            z.wr(fx.addr("sr_code_frames"), 7 << 3)
        z.sp = fx.gate_stack
        z.pc = fx.addr("p3_c4_code_only")
        measured = fx.run(fx.addr("p3_c4_code_stop"))
        sr.require(measured["t"] <= ceiling and measured["dat_writes"] == 4 and
                   measured["masked_t"] == (0 if enabled else measured["t"]) and
                   z.sp == fx.gate_stack and native.hw(z) == native.mirrors(z) == fx.home and
                   fx.get("p3_c4_value") == b"\xa1" and z.iff1 == z.iff2 == enabled,
                   f"equivalent CODE path changed backing, timing or masking: {measured}")
        code_only[name] = measured
    z.phys[mapped_byte] = previous
    result["equivalent-code-timing"] = dict(code_only, ceiling=ceiling)

    times = {}
    here = fx.state * 8192
    original = z.phys[here]
    z.phys[here] = 0xA5
    for name, enabled, wrap in (("enabled", True, False), ("pre-disabled", False, False),
                                ("generation-wrap", True, True)):
        z.iff1 = z.iff2 = enabled
        if wrap:
            z.wr(fx.addr("sr_code_frames"), 7 << 3)
        else:
            z.wr(fx.addr("sr_code_frames"), 0)
        z.hl = fx.drivers["sio"]["binding"]
        z.sp = fx.gate_stack
        z.pc = fx.addr("p3_c4_combined")
        timing = fx.run(fx.addr("p3_c4_stop"))
        sr.require(z.sp == fx.gate_stack and native.hw(z) == native.mirrors(z) == fx.home and
                   fx.get("p3_c4_value") == b"\xa5" and z.iff1 == z.iff2 == enabled and
                   timing["dat_writes"] == 6 and timing["masked_t"] == (0 if enabled else timing["t"]),
                   "combined fixture did not restore scope or fetch canonical DATA")
        times[name] = timing
    z.phys[here] = original
    ceiling = sr.read(SPEC)["combined_ceiling"]
    result["equivalent-combined-timing"] = dict(times, ceiling=ceiling)
    return result


def require_combined_ceiling(result):
    """Reject any required equivalent timing before sealing or accepting replay."""
    combined = result["equivalent-combined-timing"]
    ceiling = sr.read(SPEC)["combined_ceiling"]
    sr.require(combined["ceiling"] == ceiling, "combined timing used a different ceiling")
    for name in ("enabled", "pre-disabled", "generation-wrap"):
        sr.require(combined[name]["t"] <= ceiling,
                   f"combined {name} timing exceeds {ceiling} T: {combined[name]['t']} T")


def audit(out, plan):
    directory = out / "kernel"
    paths = [directory / (name + ".rel") for name in plan["order"]]
    link = directory / "konaos.ihx"
    checked = kp.verify_link(plan, paths, link.with_suffix(".map"), link,
                             system=plan["system"], production_image=True)
    sr.require(checked == sr.read(directory / "konaos.checked.json"), "ordinary build receipt differs from replay")
    return checked


def build_refusals(out, plan):
    directory = out / "kernel"
    paths = [directory / (name + ".rel") for name in plan["order"]]
    link = directory / "konaos.ihx"
    incomplete = deepcopy(plan)
    incomplete["pending"] = ["deliberately omit one required driver closure"]
    refusal(lambda: kp._link_resolved(incomplete, paths, out / "incomplete.ihx", "sdldz80"), "placement incomplete")
    sr.require(not (out / "incomplete.ihx").exists(), "incomplete image produced linked output")
    changed = deepcopy(plan)
    del changed["driver_callbacks"]["drv_ioc_driver:_DRIVER_FILE"]["calls"]["0x17e"]
    refusal(lambda: kp._verify_resolved(changed, paths, link.with_suffix(".map"), link, production_image=True),
            "register CALL thunks have undeclared linked consumers")
    changed = deepcopy(plan)
    changed["driver_callbacks"]["drv_v9958:_DRIVER_UI"]["identity"] = "0" * 64
    refusal(lambda: kp._verify_resolved(changed, paths, link.with_suffix(".map"), link, production_image=True),
            "callback instruction or relocation identity differs")


def control_inputs(out, plan, name):
    directory = out / "link-controls" / name
    changed = deepcopy(plan)
    paths = [out / "kernel" / (key + ".rel") for key in changed["order"]]
    if name == "claim-encoding":
        index = changed["order"].index("drv_timer_driver")
        obj = directory / paths[index].name
        paths[index] = obj
    else:
        obj = directory / "link_control.rel"
        paths.append(obj)
        changed["order"].append(obj.stem)
        changed["objects"][obj.stem] = {"place": "nucleus", "sections": ["_RCONST"], "data": []}
    return directory, obj, changed, paths


def build_link_controls(out, plan):
    log = out / "COMMANDS.log"
    for name in ("generation", "undeclared-claim", "claim-encoding"):
        directory, obj, changed, paths = control_inputs(out, plan, name)
        directory.mkdir(parents=True, exist_ok=True)
        asm = obj.with_suffix(".asm")
        if name == "claim-encoding":
            source = (out / "kernel" / asm.name).read_text()
            # Load the same DE value with real instructions and independent
            # one-byte low and high relocations.
            source, count = re.subn(r"(?m)^[ \t]*ld[ \t]+de, #_timer_irq_handler[ \t]*$",
                                    "\tld e,#<_timer_irq_handler\n\tld d,#>_timer_irq_handler", source)
            sr.require(count == 1, "timer IRQ claim assembly site differs")
        elif name == "undeclared-claim":
            source = ".globl _timer_irq_handler\n.area _RCONST\n.dw _timer_irq_handler\n"
        else:
            source = ".area _RCONST\n.db 0xa5\n"
        asm.write_text(source)
        native.run(log, ["sdasz80", "-plosgff", "-o", str(obj), str(asm)], sr.ROOT)
        modules = kp.read_objects(changed, paths)
        kp.check_unresolved(changed, modules, kp.inspect_objects(changed, modules))
        native.run(log, ["sdldz80", "-n", "-m", "-w", "-i", "konaos.ihx", *kp.link_flags(changed, modules),
                         *(str(path) for path in paths)], directory)
    directory, _, changed, paths = control_inputs(out, plan, "generation")
    check = directory / "konaos.checked.json"
    sr.write(check, kp._verify_resolved(changed, paths, directory / "konaos.map", directory / "konaos.ihx",
                                       production_image=True))
    native.run(log, ["python3", "tools/modpack.py", "compose", str(check), str(directory / "drivers")], sr.ROOT)
    # Put the ordinary receipt next to a different real link so composition
    # has to identify the mismatched artifacts before it writes output.
    (directory / "stale.checked.json").write_bytes((out / "kernel" / "konaos.checked.json").read_bytes())


def link_controls(out, plan, report):
    denied = {}
    for name in ("undeclared-claim", "claim-encoding"):
        directory, _, changed, paths = control_inputs(out, plan, name)
        if name == "undeclared-claim":
            diagnostic = "unbound CODE pointers: link_control:_RCONST:0x0"
        else:
            _, symbols = kp.mapcheck.parse_map((directory / "konaos.map").read_text())
            site = symbols["_timer_driver_init"] + 0x19
            diagnostic = f"CODE reference at {site:#x} does not match its linked consumer"
        denied[name] = refusal(lambda: kp._verify_resolved(changed, paths, directory / "konaos.map",
                                                          directory / "konaos.ihx", production_image=True),
                               diagnostic)
    directory, _, changed, paths = control_inputs(out, plan, "generation")
    alt_ihx, alt_map = directory / "konaos.ihx", directory / "konaos.map"
    alt = kp._verify_resolved(changed, paths, alt_map, alt_ihx, production_image=True)
    sr.require(alt == sr.read(directory / "konaos.checked.json") and alt["drivers"] == report["drivers"] and
               alt["driver_generation"] != report["driver_generation"] and
               alt["artifacts"][alt_ihx.name] != report["artifacts"][alt_ihx.name],
               "generation fixture needs different executable bytes and identical bindings")
    denied["stale-compose"] = refusal(lambda: modpack.compose_bound([directory / "stale.checked.json",
                                                                   directory / "stale.checked.json"]),
                                      "compose needs the actual checked link artifact")

    geom = romfspack.load_geometry(kp.MEMORY)
    current = (out / "system" / "recovery.romfs").read_bytes()
    _, rows = romfspack.parse_image(current, geom)
    stale = [(row["name"].encode("ascii"), row["flags"], row["payload"]) for row in rows]
    mixed = list(stale)
    for i, (name, flags, blob) in enumerate(stale):
        if flags != romfspack.FLAG_MOD:
            continue
        different = (directory / "drivers" / name.decode("ascii")).read_bytes()
        sr.require(different[:-pack_image.DRIVER_GENERATION_SIZE] == blob[:-pack_image.DRIVER_GENERATION_SIZE] and
                   different != blob, "generation fixture changed a driver record outside its identity")
        stale[i] = name, flags, different
        if name == b"sio.mod":
            mixed[i] = stale[i]
    stale_store = romfspack.build_image(stale, geom)
    pack_image.pack(alt_ihx.read_text(), alt_map.read_text(), stale_store, kp.MEMORY, placement=alt)
    kernel = out / "kernel"
    ihx, map_text = (kernel / "konaos.ihx").read_text(), (kernel / "konaos.map").read_text()
    normal, _ = pack_image.pack(ihx, map_text, current, kp.MEMORY, placement=report)
    sr.require(normal == (kernel / "konaos.bin").read_bytes(), "matching generation changed the ordinary image")
    denied["stale-set"] = refusal(lambda: pack_image.pack(ihx, map_text, stale_store, kp.MEMORY, placement=report),
                                  "recovery driver generation differs from the checked linked image")
    mixed_store = romfspack.build_image(mixed, geom)
    denied["stale-member"] = refusal(lambda: pack_image.pack(ihx, map_text, mixed_store, kp.MEMORY, placement=report),
                                     "sio.mod: recovery driver generation differs from the checked linked image")
    return {"matching": [report["driver_generation"], alt["driver_generation"]], "refusals": denied}


def build(output):
    home = output / STAGE
    home.mkdir(exist_ok=True)
    sr.require(home.resolve().parent == output, "invalid C4 output owner")
    out = home / ("build-" + uuid.uuid4().hex)
    out.mkdir()
    return build_in(output, out)


def build_in(output, out):
    """Build or resume an unsealed C4 output using the ordinary Make prerequisites."""
    home = output / STAGE
    sr.require(out.is_dir() and not out.is_symlink() and out.resolve().parent == home.resolve() and
               home.resolve().parent == output and not (out / "RECEIPT.json").exists(),
               "invalid or sealed C4 build directory")
    source = sr.identity()
    log = out / "COMMANDS.log"
    system = sr.read(SPEC)["system"]
    plan = kp.load_plan(kp.CONFIG, "production", system=system)
    directory = out / "kernel"
    native.run(log, ["make", "KOS_JOBS=1", f"SYSTEM={system}", f"BUILD={out / 'system'}",
                     f"SYSTEM_DIR={directory}", f"RESIDENCY_OBJDIR={out / 'native'}",
                     f"NUCLEUS_BOOT_OBJDIR={out / 'boot'}", str(directory / "konaos.bin")], sr.ROOT, timeout=900)
    sr.require(sr.read(directory / "placement.json") == plan, "production object plan changed during build")
    report = audit(out, plan)
    sr.write(out / "AUDIT.json", report)
    build_refusals(out, plan)
    build_link_controls(out, plan)
    linked = link_controls(out, plan, report)
    areas, symbols = kp.mapcheck.parse_map((directory / "konaos.map").read_text())
    common = sum(areas["_COMMON_CONST"])
    small = sum(areas["_DRIVER_SMALL_CONST"])
    probe = out / "probe.rel"
    native.run(log, ["sdasz80", "-plosgff", "-o", str(probe), str(ASM)], sr.ROOT)
    external = {name: symbols[name] for name in
                ("_ipc_sr_enter", "_ipc_invoke", "_ipc_invoke_here", "_ipc_sr_leave",
                 "sr_code_enter", "sr_code_leave")}
    code = report["providers"]["driver_small"]["code"]
    external.update(p3_c4_code_prior=plan["constants"]["KOS_DAT_SYSTEM"] + 3,
                    p3_c4_code_pages=symbols["sr_views"] + code["view"] * plan["constants"]["KOS_VIEW_SIZE"] + 7,
                    p3_c4_code_id=code["id"])
    bindings = [arg for name, value in external.items() for arg in ("-g", f"{name}={value:#x}")]
    native.run(log, ["sdldz80", "-n", "-m", "-w", "-i", str(out / "probe.ihx"),
                     "-b", f"_P3_C4_TEST={common:#x}", "-b", f"_P3_C4_LEAF={small:#x}",
                     *bindings, str(probe)], out)
    native.run(log, ["cc", "-O2", "-Wall", "-Wextra", "-shared", "-fPIC", "-o",
                     str(out / "libz80core.so"), "tests/simcore/z80core.c"], sr.ROOT)
    results = replay(out, plan, report)
    require_combined_ceiling(results)
    results["linked-admission"] = linked
    sr.require_cases(list(results), sr.read(SPEC)["cases"])
    sr.require_identity(source, sr.identity())
    receipt = out / "RECEIPT.json"
    sr.write(receipt, {"stage": STAGE, "source": source, "tools": c1.tool_pins(),
                       "results": results, "artifacts": sr.artifact_rows(out)})
    sr.write(home / "LATEST.json", {"build": out.name, "sha256": sr.digest(receipt)})
    return summary(out, results)


def verify(output):
    home = output / STAGE
    latest = sr.read(home / "LATEST.json")
    out = home / latest["build"]
    sr.require(out.resolve().parent == home.resolve() and not out.is_symlink(), "invalid C4 build owner")
    receipt = out / "RECEIPT.json"
    sr.require(latest["sha256"] == sr.digest(receipt), "stale C4 receipt")
    record = sr.read(receipt)
    sr.require(record["stage"] == STAGE and record["tools"] == c1.tool_pins(), "stale C4 toolchain")
    sr.require_identity(record["source"], sr.identity())
    sr.require(record["artifacts"] == [row for row in sr.artifact_rows(out) if row["path"] != receipt.name],
               "C4 artifact set differs from the recorded build")
    plan = kp.load_plan(kp.CONFIG, "production", system=sr.read(SPEC)["system"])
    report = audit(out, plan)
    sr.require(report == sr.read(out / "AUDIT.json"), "linked C4 report changed")
    build_refusals(out, plan)
    results = replay(out, plan, report)
    require_combined_ceiling(results)
    results["linked-admission"] = link_controls(out, plan, report)
    sr.require_cases(list(results), sr.read(SPEC)["cases"])
    sr.require(kp.dump(results) == kp.dump(record["results"]), "C4 replay differs")
    return summary(out, results)


def summary(out, results):
    return {"stage": STAGE, "status": "scoped-driver-replay", "build": str(out),
            "cases": len(results), "timing_within_ceiling": True}
