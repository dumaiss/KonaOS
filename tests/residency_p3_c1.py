"""Build and independently replay the bounded native system object link."""
import json
import re
from pathlib import Path
import shutil
import struct
import uuid

from tests import residency_f4a as native, system_residency as sr
from tools import ihx, mapcheck

ROOT = sr.ROOT
SPEC = ROOT / "tests/target/residency/p3_c1.json"
OBJECTS = (
    "p3_c1", "view_static", "view_dynamic", "view_manager", "view_boot",
    "page_copy", "view_ops", "mapping", "page_zero", "entry", "sdcc_helpers",
    "irq_entry", "pages", "pages_init", "view", "xmem", "irq_code_end",
)
TOOLS = ("make", "sdcc", "sdasz80", "sdldz80", "cc")
STAGE = "p3-c1"
PIN = b"\xA5\xC3"


def application_metadata(counts):
    return (("_private_objects", counts["SR_TABLE_PAGES"] * 10 +
             counts["SR_PROCESSES"] * counts["SR_APPLICATION_OBJECTS"]),
            ("_shm_names", counts["SR_PUBLICATIONS"] * 14),
            ("_shm_links", counts["SR_PROCESSES"] * counts["SR_PUBLICATIONS"]))


def layout(areas, symbols, spec, counts):
    intervals = {}
    for name, (low, limit) in spec["areas"].items():
        start, size = areas.get(name, (None, 0))
        sr.require(start == low and 0 < size <= limit - low, "linked area outside " + name)
        intervals[name] = [start, start + size]
    stack_low, stack_high = (symbols[f"kos_system_stack_{bound}"] for bound in ("bottom", "top"))
    sr.require(stack_high - stack_low == 1024 and
               intervals["_C1_STACK"] == [stack_low - 2, stack_high + 2], "bad foreground stack extent")
    widths = [counts[name] * 4 for name in ("SR_CODE_CAPACITY", "SR_DATA_CAPACITY", "SR_DATA6_CAPACITY")]
    frames = [symbols[f"sr_{kind}_frames"] for kind in ("code", "data5", "data6")]
    for i, (start, size) in enumerate(zip(frames, widths)):
        sr.require(start >> 8 == (start + size - 1) >> 8, "frame array crosses a low-byte boundary")
        end = frames[i + 1] if i + 1 < len(frames) else symbols["sr_frames_end"]
        sr.require(start + size == end, "bad activation frame extent")
    sr.require(intervals["_VIEW_FRAMES"] == [frames[0], symbols["sr_frames_end"]],
               "frame array outside declared backing")
    sr.require(symbols["sr_views_end"] - symbols["sr_views"] == counts["SR_VIEW_MAX"] * 13,
               "wrong prepared view table size")
    system = counts["SR_OBJECT_MAX"] - counts["SR_APPLICATION_OBJECTS"]
    pos = intervals["_METADATA"][0]
    for name, length in (("_xmem_table", system * counts["SR_OBJECT_SIZE"]),
                         *application_metadata(counts)):
        sr.require(symbols[name] == pos, "wrong XMEM table size or backing")
        pos += length
    sr.require(intervals["_METADATA"][1] == pos, "wrong XMEM metadata extent")
    for target, area in (("_kos_xmem_system_manage", "_MANAGER"), ("c1_body", "_C1_PEER"),
                         ("sr_system_bootstrap", "_VIEW_BOOT"), ("sr_dynamic", "_CODE"),
                         ("_kos_xmem_system_invoke", "_CODE"), ("_kos_driver_copy", "_CODE")):
        lo, hi = intervals[area]
        sr.require(lo <= symbols[target] < hi, f"{target} outside {area}")
    return intervals


def configuration():
    from tools.gen_view_layout import capacities
    return capacities(sr.read(ROOT / "kernel/memory/view_layout.json"))


def row(gen, zone, obj, entry, *pages):
    return bytes([gen, 127, zone, 0, obj, entry, len(pages), *pages]).ljust(13, b"\0")


def providers(bindings, objects, spec, counts):
    view_size, object_size = 13, counts["SR_OBJECT_SIZE"]
    sr.require(len(bindings) == 2 + counts["SR_PINNED_MAX"] * view_size and
               len(objects) == counts["SR_BOOT_OBJECTS"] * object_size, "bad provider extent")
    rows = [bindings[at:at + view_size] for at in range(2, len(bindings), view_size)]
    records = [objects[at:at + object_size] for at in range(0, len(objects), object_size)]
    for i, record in enumerate(records):
        if i < len(rows) and not any(rows[i]):
            sr.require(not any(record), f"unused pin {i} owns a boot object")
            continue
        used, pid, gen, count, _, kind = record[:6]
        requested = int.from_bytes(record[6:8], "little")
        pages = record[8:8 + count]
        sr.require(used == gen == 1 and pid == 0 and kind == 2 and
                   0 < count <= 16 and 0 < requested <= count * native.PAGE and
                   all(page >= 0x80 for page in pages) and len(set(pages)) == count,
                   f"invalid boot object {i}")
        if i < len(rows):
            flags, pid, zone, below, obj, entry, width = rows[i][:7]
            shape = (1, 3, 2) if flags & 8 else (entry - 3, entry, 1)
            sr.require(pid == counts["SR_OWNER"] and not below and obj == 32 + i and
                       (zone, entry, width) == shape and flags & 7 and
                       (i < 3 and flags & 0x88 == 0x88 or
                        i >= 3 and flags & 0x88 == 0 and entry in (5, 6)) and
                       rows[i][7:7 + width] == pages, f"invalid prepared view {i}")
    for name, ident, entry, pages in (
            ("CODE", bindings[0], 3, bytes(spec["overlays"]["_MANAGER"])),
            ("DATA", bindings[1], 6, bytes([spec["system"][6]]))):
        index, gen = ident >> 3, ident & 7
        sr.require(index < len(rows) and gen != 0, f"malformed manager {name} binding")
        selected = rows[index]
        sr.require(selected[0] & 7 == gen and selected[5] == entry and
                   selected[7:7 + selected[6]] == pages, f"wrong linked manager {name} backing")


class Fixture:
    def __init__(self, out, image_dir=None):
        image_dir = out if image_dir is None else image_dir
        self.spec = sr.read(SPEC)
        self.counts = configuration()
        first_mutable = self.counts["SR_PINNED_MAX"] * 8
        self.first_view, self.second_view = first_mutable + 1, first_mutable + 9
        self.first_home = self.counts["SR_APPLICATION_OBJECTS"] + self.counts["SR_PINNED_MAX"]
        self.first_object = self.counts["SR_APPLICATION_OBJECTS"] + self.counts["SR_BOOT_OBJECTS"]
        self.view_bytes = self.counts["SR_VIEW_MAX"] * 13
        self.object_bytes = ((self.counts["SR_OBJECT_MAX"] - self.counts["SR_APPLICATION_OBJECTS"]) *
                             self.counts["SR_OBJECT_SIZE"])
        self.areas, self.s = mapcheck.parse_map((image_dir / "fixture.map").read_text())
        self.intervals = layout(self.areas, self.s, self.spec, self.counts)
        self.sim = native.board_module(out)
        self.image = bytearray(0x2A000)
        for address, value in ihx.parse_ihx((image_dir / "fixture.ihx").read_text(), top=len(self.image)).items():
            self.image[address] = value
        self.boot_rows = self.views()
        self.objects = self.boot_objects()
        providers(self.boot_rows, self.objects, self.spec, self.counts)
        listing = (out / "objects/xmem.lst").read_text()
        recheck = re.search(r"^\s*([0-9A-Fa-f]{8})\s+\d+ _kos_xmem_system_expected:", listing, re.M)
        sr.require(recheck is not None, "missing linked publication recheck")
        offset = int(recheck[1], 16)
        self.s["recheck_owner"] = self.intervals["_MANAGER"][0] + offset

    def addr(self, symbol):
        return self.s[symbol] & 0xffff

    def views(self):
        manager = self.spec["overlays"]["_MANAGER"]
        peer = self.spec["overlays"]["_C1_PEER"]
        metadata = self.spec["system"][self.addr("_xmem_table") >> 13]
        rows = (row(0x89, 1, 32, 3, *peer), row(0x89, 1, 33, 3, *manager),
                row(0x89, 1, 34, 3, 0xA2, 0xA3), row(1, 2, 35, 5, 0xA4),
                row(1, 3, 36, 6, metadata), row(1, 3, 37, 6, 0xA6),
                row(1, 2, 38, 5, 0xA7))
        unused = self.counts["SR_PINNED_MAX"] - len(rows)
        sr.require(unused >= 0, "configured pins cannot hold the fixture providers")
        return b"\x09\x21" + b"".join(rows) + bytes(unused * 13)

    def boot_objects(self):
        pages = [tuple(self.boot_rows[2 + 13*i + 7:2 + 13*i + 7 + self.boot_rows[2 + 13*i + 6]])
                 for i in range(self.counts["SR_PINNED_MAX"])]
        pages.extend(((self.spec["system"][3],), (self.spec["system"][4],)))
        empty = bytes(self.counts["SR_OBJECT_SIZE"])
        return b"".join(bytes([1, 0, 1, len(group), 0, 2]) + b"\x00\x20" +
                        bytes(group).ljust(16, b"\0") + b"\0\0" if group else empty for group in pages)

    def manager_page(self, symbol):
        offset = self.s[symbol] - self.intervals["_MANAGER"][0]
        sr.require(0 <= offset < self.areas["_MANAGER"][1], "manager witness outside CODE")
        return self.spec["overlays"]["_MANAGER"][offset // native.PAGE]

    def physical(self, addr):
        return native.physical(self.spec["system"][addr >> 13], addr)

    def data(self, z, symbol, length=1, offset=0):
        pos = self.physical(self.addr(symbol) + offset)
        return bytes(z.phys[pos:pos + length])

    def put(self, z, symbol, data, offset=0):
        if isinstance(data, int):
            data = bytes([data])
        pos = self.physical(self.addr(symbol) + offset)
        z.phys[pos:pos + len(data)] = data

    def word(self, z, symbol, value):
        self.put(z, symbol, struct.pack("<H", value))

    def fresh(self):
        z = self.sim.Z80(bytes(range(256)) * 2048, b"")
        pages = self.spec["system"]
        for i, page in enumerate(pages):
            z.phys[page * native.PAGE:(page + 1) * native.PAGE] = self.image[i*native.PAGE:(i+1)*native.PAGE]
        for name, overlay in self.spec["overlays"].items():
            start = self.spec["areas"][name][0]
            for i, page in enumerate(overlay):
                z.phys[page*native.PAGE:(page+1)*native.PAGE] = self.image[start+i*native.PAGE:start+(i+1)*native.PAGE]
        for page in self.spec["working"][:1]:
            z.phys[page * native.PAGE:(page+1) * native.PAGE] = self.image[:native.PAGE]
        for idx, page in enumerate(pages + self.spec["working"]):
            z.mapper.io_write(idx, page)
        z.mapper.io_write(0x800f, 2)
        z.phys[native.DAT:native.DAT + 17] = bytes(pages + self.spec["working"] + [2])
        self.put(z, "c1_bindings", self.boot_rows)
        self.put(z, "c1_objects", self.objects)
        reserved = set(pages + self.spec["working"] + [0x8F, 0xA2, 0xA3, 0xA4, 0xA6, 0xA7, 0xB6, 0xB7])
        for group in self.spec["overlays"].values():
            reserved.update(group)
        self.put(z, "c1_reserved", bytes(sorted(reserved)) + b"\0")
        self.put(z, "c1_stack_guard_low", PIN)
        self.put(z, "c1_stack_guard_high", PIN)
        for page in (0xA1, 0xA4, 0xA6, 0xA7):
            z.phys[page * native.PAGE] = page
        z.sp = self.addr("kos_system_stack_top")
        z.iff1 = z.iff2 = False
        return z

    def ready(self, enabled=True):
        z = self.fresh()
        self.run(z, "c1_reset")
        sr.require(self.data(z, "sr_system_ready") == b"\1", "bootstrap not ready")
        z.iff1 = z.iff2 = enabled
        return z

    def run(self, z, root, stop="c1_stop", *, hook=None, stack_check=True):
        start = z.tstates
        outputs, seen = [], []
        z.pc, z.halted = self.addr(root), False
        saved = z.sp, z.iff1, z.iff2
        low = z.sp
        copy_top = self.addr("kos_driver_copy_stack_top")
        copy_base = self.addr("kos_driver_copy_stack")
        copy_low = copy_top
        copy_active = False
        for _ in range(150000):
            if z.pc == self.addr(stop):
                break
            page = z.mapper.physical(z.pc) >> 13
            sr.require(page in (0x80, 0x81, 0x83, 0xA0, *self.spec["overlays"]["_MANAGER"], 0xFF, 0x90),
                       f"unexpected fetch {page:02x}:{z.pc:04x}")
            if hook:
                hook(z, page)
            irq = z.nmi_pending or (z.int_pending and z.iff1 and not z.ei_delay)
            output = native.dat_output(z) if not irq else None
            if output:
                slot, value = output
                sr.require(slot not in (1, 2, 9, 10), "nucleus/application fixed mapping write")
                if not self.addr("_irq_dispatch") <= z.pc < self.addr("_process_current_pid"):
                    sr.require(native.mirrors(z)[slot] == value, "DAT mirror must precede OUT")
                outputs.append((slot, value))
            if (not z.mapper.dat_bank and
                    self.addr("kos_system_stack_bottom") <= z.sp <= self.addr("kos_system_stack_top")):
                sr.require(z.mapper.physical(z.sp - 1) >> 13 == 0x82, "lost foreground stack backing")
                low = min(low, z.sp)
            copy_active |= z.pc == self.addr("copy_stack_active") and page == 0x81
            if copy_active and page == 0x81 and not self.addr("_irq_dispatch") <= z.pc < self.addr("_process_current_pid"):
                sr.require(copy_base <= z.sp <= copy_top, "copy stack overflow")
                sr.require(z.mapper.physical(z.sp - 1) >> 13 == 0x82, "lost copy stack backing")
                copy_low = min(copy_low, z.sp)
            if z.pc == self.addr("copy_stack_restore") and page == 0x81:
                copy_active = False
            seen.append((bool(z.iff1), z.tstates))
            z.step()
        else:
            raise ValueError(f"{root} never reached {stop} at {z.pc:04x}")
        sr.require(native.hw(z) == native.mirrors(z), "final hardware/mirror divergence")
        sr.require(self.data(z, "c1_stack_guard_low", 2) == self.data(z, "c1_stack_guard_high", 2) == PIN,
                   "foreground stack guard changed")
        if stack_check:
            sr.require(saved == (z.sp, z.iff1, z.iff2), "return SP/IFF changed")
        ticks = [tick for _, tick in seen] + [z.tstates]
        masked = sum(ticks[i+1] - t for i, (iff, t) in enumerate(seen) if not iff)
        return {"t": z.tstates - start, "masked": masked, "out": outputs,
                "foreground": saved[0] - low,
                "copy": self.addr("kos_driver_copy_stack_top") - copy_low}

    def call(self, z, root, *, hook=None):
        sp, iff1, iff2 = z.sp, z.iff1, z.iff2
        z.sp -= 2
        z.wr(z.sp, self.addr("c1_stop") & 255)
        z.wr(z.sp + 1, self.addr("c1_stop") >> 8)
        metric = self.run(z, root, hook=hook, stack_check=False)
        sr.require((z.sp, z.iff1, z.iff2) == (sp, iff1, iff2), f"{root} lost return SP/IFF")
        return metric

    def dynamic(self, z, op, ident, error=0, old=0, hook=None):
        z.hl, z.de = (op << 8) | ident, old
        metric = self.call(z, "sr_dynamic", hook=hook)
        sr.require((z.a if z.f & 1 else 0) == error, f"operation {op}/{ident}: result {z.a}/{z.f}")
        return z.a, metric

    def request(self, z, op, *, expected=0, size=0, preserve=0, source=0, count=0,
                source_offset=0, append_at=0, append=0, header=0, header_len=0,
                buffer=0, offset=0, length=0, owner=0, view=0, error=0, hook=None):
        self.put(z, "c1_request", struct.pack("<BBHHHHHBHHHHHHHH", op, view, owner, expected,
                 size, preserve, source, count, source_offset, append_at, append, header,
                 header_len, buffer, offset, length))
        z.hl = self.addr("c1_request")
        metric = self.call(z, "_kos_xmem_system_invoke", hook=hook)
        sr.require(z.de == (-error & 0xffff), f"manager {op}: {z.de:04x}, expected error {error}")
        return self.data(z, "c1_request", 2)[1], metric

    def mapping_state(self, z):
        return (native.hw(z), native.mirrors(z), z.sp, z.iff1, z.iff2,
                self.data(z, "sr_runtime_state", 7))

    def object(self, z, handle):
        index = handle >> 4
        if index < self.counts["SR_APPLICATION_OBJECTS"]:
            process = self.spec["system"][5] * native.PAGE + 256
            page, slot = z.phys[process+253:process+255]
            sr.require(page >= 128 and slot < 9, "invalid process object table")
            at = page*native.PAGE + slot*832 + index*26
            return bytes(z.phys[at:at+26])
        return self.data(z, "_xmem_table", 26, (index - self.counts["SR_APPLICATION_OBJECTS"]) * 26)

    def owner(self, z):
        return int.from_bytes(self.data(z, "c1_owner", 2), "little")

    def view(self, z, ident, data):
        self.put(z, "sr_views", data, (ident >> 3) * 13)


def bootstrap(fx):
    z = fx.fresh()
    for name, size in (("sr_runtime_state", 7), ("sr_dynamic_state", fx.s["sr_dynamic_size"]),
                       ("sr_code_frames", 44), ("sr_views", fx.view_bytes), ("_xmem_table", fx.object_bytes),
                       *application_metadata(fx.counts)):
        fx.put(z, name, b"\xff" * size)
    checked = []

    def before_publish(cpu, page):
        if (cpu.pc, page) != (fx.addr("sr_system_publish_ready"), 0x83):
            return
        sr.require(fx.data(cpu, "sr_system_ready") == b"\0", "published before initialization")
        sr.require(fx.data(cpu, "sr_code_frames", 44) == b"\0\x7F\0\0" * 11, "frame reset")
        sr.require(fx.data(cpu, "sr_runtime_state", 7) == bytes(7), "native state reset")
        sr.require(fx.data(cpu, "sr_dynamic_state", fx.s["sr_dynamic_size"]) == bytes(fx.s["sr_dynamic_size"]),
                   "continuation reset")
        mutable_views = bytes(fx.counts["SR_MUTABLE_VIEWS"] * 13)
        object_size = fx.counts["SR_OBJECT_SIZE"]
        mutable_objects = bytes(fx.counts["SR_MUTABLE_OBJECTS"] * object_size)
        sr.require(fx.data(cpu, "sr_views", fx.view_bytes) == fx.boot_rows[2:] + mutable_views,
                   "prepared view installation")
        sr.require(fx.data(cpu, "_xmem_table", fx.object_bytes) == fx.objects + mutable_objects,
                   "object reset")
        for name, size in application_metadata(fx.counts):
            sr.require(fx.data(cpu, name, size) == bytes(size), "dirty application metadata " + name)
        sr.require(fx.data(cpu, "sr_home", 4) == bytes(fx.spec["system"][3:7]), "capture home")
        checked.append(page)

    metric = fx.run(z, "c1_reset", hook=before_publish)
    sr.require(checked == [0x83] and fx.data(z, "sr_system_ready") == b"\1", "missing ready-last transition")
    return metric


def ready_refusal(fx):
    z = fx.fresh()
    _, refused = fx.request(z, 2, expected=0x201, error=4)
    sr.require(not refused["out"], "unready manager mapped")
    fx.dynamic(z, 3, fx.first_view, error=4)
    for offset, value in ((0, 0), (1, 0x49), (2 + 4*13 + 2, 2), (2 + 4*13 + 7, 0x95)):
        fx.put(z, "c1_bindings", fx.boot_rows)
        fx.put(z, "c1_bindings", value, offset)
        fx.run(z, "c1_reset")
        sr.require(z.f & 1 and z.a == 2 and fx.data(z, "sr_system_ready") == b"\0", "invalid bootstrap accepted")
        pinned_bytes = fx.counts["SR_PINNED_MAX"] * 13
        sr.require(fx.data(z, "sr_views", pinned_bytes) == bytes(pinned_bytes) and
                   fx.data(z, "sr_manager_code_id", 6) == bytes(6), "bootstrap leaked staging")
    fx.put(z, "c1_bindings", fx.boot_rows)
    fx.run(z, "c1_reset")
    before = fx.data(z, "sr_views", fx.view_bytes)
    fx.run(z, "c1_reset")
    sr.require(z.f & 1 and z.a == 4 and fx.data(z, "sr_views", fx.view_bytes) == before, "reinit allowed")
    return {"bad_providers": 4, "retry": True}


def nest(fx):
    z = fx.ready()
    home = fx.mapping_state(z)
    fx.view(z, fx.first_view, row(0x89, 1, fx.first_home, 3, 0xA0, 0xA1))
    fx.view(z, fx.second_view, row(1, 2, fx.first_home + 1, 5, 0xA4))
    code, _ = fx.dynamic(z, 3, fx.first_view)
    sr.require(native.hw(z)[3:5] == [0xA0, 0xA1], "CODE page pair")
    fx.dynamic(z, 1, fx.second_view)
    sr.require(native.hw(z)[5] == 0xA4, "DATA5 page")
    fx.dynamic(z, 2, fx.second_view)
    fx.view(z, fx.second_view, row(2, 3, fx.first_home + 1, 6, 0xA6))
    fx.dynamic(z, 1, fx.second_view + 1)
    same, info = fx.dynamic(z, 3, fx.first_view)
    sr.require(not info["out"] and native.hw(z)[6] == 0xA6, "resident CODE generated DAT writes")
    fx.dynamic(z, 4, code, error=4)
    fx.dynamic(z, 4, same)
    fx.dynamic(z, 2, fx.second_view + 1)
    fx.dynamic(z, 4, code)
    sr.require(fx.mapping_state(z) == home, "nested predecessor not restored")
    return {"handles": [code, same], "resident": info}


def native_refusals(fx):
    z = fx.ready()
    fx.view(z, fx.first_view, row(0x89, 1, fx.first_home, 3, 0xA0, 0xA1))
    fx.view(z, fx.second_view, row(1, 2, fx.first_home + 1, 6, 0xA6))
    before = fx.mapping_state(z)
    fx.dynamic(z, 1, fx.second_view, error=2)
    fx.dynamic(z, 3, fx.first_view - 1, error=2)
    fx.dynamic(z, 3, fx.first_view + 1, error=2)
    fx.put(z, "sr_views", 1, (fx.first_view >> 3) * 13 + 1)
    fx.dynamic(z, 3, fx.first_view, error=2)
    sr.require(fx.mapping_state(z) == before, "view refusal changed state")
    fx.put(z, "sr_views", 127, (fx.first_view >> 3) * 13 + 1)
    tokens = [fx.dynamic(z, 3, fx.first_view)[0] for _ in range(fx.counts["SR_CODE_CAPACITY"])]
    before = fx.mapping_state(z)
    fx.dynamic(z, 3, fx.first_view, error=6)
    fx.dynamic(z, 4, tokens[0], error=4)
    sr.require(fx.mapping_state(z) == before, "capacity or wrong-top refusal changed state")
    for token in reversed(tokens):
        fx.dynamic(z, 4, token)
    fx.dynamic(z, 4, tokens[-1], error=2)
    return {"capacity": len(tokens)}


def continuation(fx):
    z = fx.ready()
    fx.view(z, fx.first_view, row(1, 3, fx.first_home, 6, 0xA6))
    fx.dynamic(z, 1, fx.first_view)
    z.a = fx.first_view
    fx.call(z, "sr_capture")
    serial = z.de
    sr.require(not z.f & 1 and serial, "missing retained serial")
    fx.dynamic(z, 2, fx.first_view, error=4)
    z.a, z.de = 0, serial + 1
    fx.call(z, "sr_settle")
    sr.require(z.f & 1 and z.a == 2, "stale continuation accepted")
    z.a, z.de = 1, serial
    fx.call(z, "sr_settle")
    sr.require(not z.f & 1 and native.hw(z)[6] == fx.spec["system"][6], "retained DATA predecessor")
    return {"serial": serial}


def owner(output):
    path = output / STAGE
    sr.require(not path.is_symlink(), "symlinked native output")
    return path


def tool_pins():
    pins = {}
    for name in TOOLS:
        path = Path(shutil.which(name)).resolve()
        pins[name] = {"path": str(path), "sha256": sr.digest(path)}
    return pins


def mandatory():
    names = sr.read(SPEC)["cases"]
    sr.require_cases(names, tuple(CASES))
    return names


def complete_artifacts(out, rows):
    names = [row["path"] for row in rows]
    sr.require(len(names) == len(set(names)), "duplicate link artifact")
    required = {"fixture.ihx", "fixture.map", "libz80core.so", "command.log", "objects/xmem.lst"}
    required.update(f"objects/{name}.rel" for name in OBJECTS)
    sr.require(required.issubset(names), "missing mandatory link artifact")
    for entry in rows:
        sr.checked_file(out, entry)


def replay(out):
    fx = Fixture(out)
    results = {}
    for name in mandatory():
        try:
            results[name] = {"status": "pass", **CASES[name](fx)}
        except (AssertionError, ValueError, KeyError) as exc:
            raise ValueError(f"{name}: {exc}") from exc
    return results, fx.intervals


def build(output):
    home = owner(output)
    home.mkdir(exist_ok=True)
    out = home / ("build-" + uuid.uuid4().hex)
    out.mkdir()
    log, target = out / "command.log", out / "objects"
    source, tools = sr.identity(), tool_pins()
    native.run(log, ["make", "KOS_JOBS=1", f"RESIDENCY_OBJDIR={target}", "residency-native-objects"], ROOT)
    flags = [token for name, (start, _) in sr.read(SPEC)["areas"].items()
             for token in ("-b", f"{name}={start:#x}")]
    native.run(log, ["sdldz80", "-n", "-m", "-w", "-i", str(out / "fixture.ihx"),
                     *flags, *(str(target / (name + ".rel")) for name in OBJECTS)], ROOT)
    native.run(log, ["cc", "-O2", "-Wall", "-Wextra", "-shared", "-fPIC", "-o",
                     str(out / "libz80core.so"), "tests/simcore/z80core.c"], ROOT)
    results, intervals = replay(out)
    sr.require_identity(source, sr.identity())
    receipt = {"stage": STAGE, "source": source, "tools": tools, "cases": list(results),
               "results": results, "areas": intervals, "artifacts": sr.artifact_rows(out)}
    complete_artifacts(out, receipt["artifacts"])
    sr.write(out / "RECEIPT.json", receipt)
    sr.write(home / "LATEST.json", {"build": out.name, "sha256": sr.digest(out / "RECEIPT.json")})
    return {"stage": STAGE, "build": str(out), "cases": len(results), "status": "pass"}


def verify(output):
    home = owner(output)
    latest = sr.read(home / "LATEST.json")
    name = latest["build"]
    sr.require(name.startswith("build-") and Path(name).name == name, "unsafe receipt selection")
    out = home / name
    path = out / "RECEIPT.json"
    sr.require(not out.is_symlink() and not path.is_symlink(), "symlinked native receipt")
    sr.require(sr.digest(path) == latest["sha256"], "stale native receipt")
    receipt = sr.read(path)
    sr.require(receipt["stage"] == STAGE and receipt["tools"] == tool_pins(), "stale native tools or stage")
    sr.require_identity(receipt["source"], sr.identity())
    required_cases = mandatory()
    sr.require_cases(receipt["cases"], required_cases)
    recorded = receipt.get("results", {})
    sr.require_cases(list(recorded), required_cases)
    sr.require(all(row.get("status") == "pass" for row in recorded.values()),
               "mandatory result failed or skipped")
    complete_artifacts(out, receipt["artifacts"])
    results, intervals = replay(out)
    sr.require(receipt["results"] == json.loads(json.dumps(results)) and receipt["areas"] == intervals,
               "native replay disagrees with sealed evidence")
    sr.require_identity(receipt["source"], sr.identity())
    return {"stage": STAGE, "build": str(out), "cases": len(results), "status": "pass", "rebuilt": False}


def manager_evicted(fx):
    z = fx.ready()
    fx.view(z, fx.first_view, row(0x89, 1, fx.first_home, 3, 0xA0, 0xA1))
    fx.view(z, fx.second_view, row(1, 3, fx.first_home + 1, 6, 0xA6))
    token, _ = fx.dynamic(z, 3, fx.first_view)
    fx.dynamic(z, 1, fx.second_view)
    before = fx.mapping_state(z)
    fetched = []

    def manager(cpu, page):
        if cpu.pc == fx.addr("_kos_xmem_system_manage"):
            fetched.append(page)

    _, result = fx.request(z, 2, expected=0x201, hook=manager)
    sr.require(fetched == [fx.manager_page("_kos_xmem_system_manage")] and fx.mapping_state(z) == before, "evicted manager did not restore caller")
    sr.require(result["out"] == [(6, 0x86), (3, 0xB2), (4, 0xB3), (3, 0xA0), (4, 0xA1), (6, 0xA6)],
               "manager CODE/DATA restoration order")
    fx.dynamic(z, 2, fx.second_view)
    fx.dynamic(z, 4, token)
    return result


def replacement(fx):
    z = fx.ready()
    owner, buffer = fx.addr("c1_owner"), fx.addr("c1_buffer")
    fx.put(z, "c1_buffer", b"ABCD")
    view, _ = fx.request(z, 1, owner=owner, size=12, header=buffer, header_len=4)
    old = fx.owner(z)
    sr.require(old >> 4 == fx.first_object and fx.object(z, old)[:4] == b"\1\0\1\1", "wrong system membership")
    pg = fx.object(z, old)[8]
    sr.require(fx.data(z, "_kos_page_owner", 1, pg - 0x80) == b"\x80", "wrong allocator ownership")
    fx.request(z, 2, expected=old, buffer=buffer + 16, length=4)
    sr.require(fx.data(z, "c1_buffer", 4, 16) == b"ABCD", "readback")
    fx.put(z, "c1_buffer", b"xy\x05")
    new_view, measurement = fx.request(z, 1, owner=owner, expected=old, size=12, preserve=4,
                                     header=buffer, header_len=2, source=buffer + 2, count=1,
                                     append_at=5, source_offset=65, append=3)
    new = fx.owner(z)
    sr.require(new >> 4 == fx.first_object + 1 and new_view != view and fx.object(z, old)[0] == 0,
               "new owner not published or old not retired")
    fx.request(z, 2, expected=new, buffer=buffer + 16, length=12)
    sr.require(fx.data(z, "c1_buffer", 12, 16) == b"xyCD\0ABC\0\0\0\0", "prefix/header/append payload")
    fx.request(z, 5, expected=new, owner=owner)
    sr.require(not fx.owner(z) and not fx.object(z, new)[0], "free failed")
    fx.request(z, 1, owner=owner, size=12)
    sr.require(fx.owner(z) >> 4 == fx.first_object and fx.owner(z) != old, "free/reuse generation")
    return {"old": old, "new": new, "reused": fx.owner(z), "copy": measurement}


def object_refusals(fx):
    z = fx.ready()
    owner = fx.addr("c1_owner")
    view, _ = fx.request(z, 1, owner=owner, size=64)
    old = fx.owner(z)
    old_data = fx.object(z, old)
    fx.request(z, 2, expected=0x001, error=2)
    fx.put(z, "_xmem_table", 17, 3)
    fx.request(z, 2, expected=0x201, error=2)
    fx.put(z, "_xmem_table", fx.objects[:26], 0)
    fx.put(z, "_xmem_table", 0x90, 8)
    fx.put(z, "_kos_page_owner", 0x20, 0x10)
    fx.request(z, 3, expected=0x201, length=1, error=2)
    fx.put(z, "_xmem_table", fx.objects[:26], 0)

    def refusal(error, **opts):
        before = fx.mapping_state(z)
        owners = fx.data(z, "_kos_page_owner", 128)
        body_at = native.physical(old_data[8], 0)
        body = bytes(z.phys[body_at:body_at + 64])
        fx.request(z, 1, owner=owner, expected=old, size=128, preserve=32, error=error, **opts)
        sr.require(fx.mapping_state(z) == before and fx.owner(z) == old, "refused replacement published")
        sr.require(fx.object(z, old) == old_data and fx.data(z, "_kos_page_owner", 128) == owners,
                   "refused replacement lost old row or leaked ownership")
        sr.require(bytes(z.phys[body_at:body_at + 64]) == body, "refusal changed old bytes")

    fx.dynamic(z, 1, view)
    refusal(4)
    fx.view(z, fx.second_view, row(1, 3, fx.first_home + 1, 6, 0xA6))
    fx.dynamic(z, 1, fx.second_view)
    refusal(6)  # Both prepared views occupied.
    fx.request(z, 5, owner=owner, expected=old, error=4)
    fx.dynamic(z, 2, fx.second_view)
    fx.dynamic(z, 2, view)
    fx.request(z, 4, expected=old, view=view)
    refusal(2, header=0xA000, header_len=2)
    owners = fx.data(z, "_kos_page_owner", 128)
    body_at = native.physical(old_data[8], 0)
    body = bytes(z.phys[body_at:body_at + 64])
    staged = []
    staged_handle = ((fx.first_object + 1) << 4) | 1

    def change_owner(cpu, page):
        if (cpu.pc, page) == (fx.addr("recheck_owner"), fx.manager_page("recheck_owner")):
            sr.require(fx.object(cpu, staged_handle)[0] == 1, "replacement has not staged its row")
            row = fx.object(cpu, staged_handle)
            sr.require(fx.data(cpu, "_kos_page_owner", 1, row[8] - 0x80) == b"\x80",
                       "replacement has not staged its backing")
            fx.word(cpu, "c1_owner", 0x777)
            staged.append(row[8])

    fx.request(z, 1, owner=owner, expected=old, size=128, preserve=32, error=2, hook=change_owner)
    sr.require(len(staged) == 1 and fx.owner(z) == 0x777 and not fx.object(z, staged_handle)[0] and
               fx.data(z, "_kos_page_owner", 128) == owners and fx.object(z, old) == old_data and
               bytes(z.phys[body_at:body_at + 64]) == body, "publication rollback leaked or overwrote predecessor")
    fx.request(z, 1, owner=owner, expected=old, size=128, error=2)

    z = fx.fresh()
    fx.put(z, "c1_reserved", bytes(range(0x80, 0x100)) + b"\0")
    fx.run(z, "c1_reset")
    owners = fx.data(z, "_kos_page_owner", 128)
    fx.request(z, 1, owner=owner, size=64, error=6)
    sr.require(fx.data(z, "_kos_page_owner", 128) == owners and not fx.owner(z), "failed allocation leaked")
    return {"refusals": 9, "late_publication_rollback": staged}


def stack_request(fx):
    z = fx.ready()
    entry = fx.addr("kos_system_stack_bottom") + 173
    tested = []
    for sp, request, error in ((entry + 2, fx.addr("c1_request"), 2),
                               (entry + 1, fx.addr("c1_request"), 4),
                               (0xA100, fx.addr("c1_request"), 4),
                               (0x5B00, 0x5FE4, 2), (0x5B00, 0x8000, 2)):
        z.sp, z.hl = sp, request
        before = fx.mapping_state(z)
        metric = fx.call(z, "_kos_xmem_system_invoke")
        sr.require(z.de == (-error & 0xffff) and fx.mapping_state(z) == before,
                   "stack/request refusal mutated state")
        if sp != entry + 2:
            sr.require(not metric["out"], "invalid stack/request remapped")
        tested.append([sp - 2, request, z.de])
    z.sp = 0xA100
    fx.view(z, fx.first_view, row(1, 3, fx.first_home, 6, 0xA6))
    before = fx.mapping_state(z)
    fx.dynamic(z, 1, fx.first_view, error=4)
    sr.require(fx.mapping_state(z) == before, "dynamic entry changed private stack backing")
    return {"cases": tested}


def copy_restoration(fx):
    z = fx.ready()
    fx.view(z, fx.first_view, row(1, 2, fx.first_home + 1, 5, 0xA4))
    fx.dynamic(z, 1, fx.first_view)
    before = fx.mapping_state(z)
    _, result = fx.request(z, 1, owner=fx.addr("c1_owner"), size=64)
    sr.require(fx.mapping_state(z) == before and result["copy"] <= 18, "copy lost held DATA or exceeded stack")
    z = fx.ready()

    def overflow(cpu, page):
        if (cpu.pc, page) == (fx.addr("copy_stack_active"), 0x81):
            cpu.sp = fx.addr("kos_driver_copy_stack") - 1

    try:
        fx.request(z, 1, owner=fx.addr("c1_owner"), size=64, hook=overflow)
    except ValueError as exc:
        sr.require("copy stack overflow" in str(exc), str(exc))
    else:
        raise ValueError("copy stack overflow accepted")
    return result


def interrupt_probe(fx, kind, site, slot):
    z = fx.ready()
    fx.view(z, fx.first_view, row(1, 3, fx.first_home, 6, 0xA6))
    z.im, z.i = 2, 0xEE
    ptr = native.physical(0xff, 0xEE20)
    z.phys[ptr:ptr+2] = fx.addr("irq_ctc0_stub").to_bytes(2, "little")
    fired = []

    def interrupt(cpu, page):
        if fired or (cpu.pc, page) != (fx.addr(site), 0x81):
            return
        pc, sp = cpu.pc, cpu.sp
        registers = tuple(getattr(cpu, name) for name in native.REGISTERS)
        hardware, mirrors = native.hw(cpu), native.mirrors(cpu)
        sr.require(hardware[slot] != mirrors[slot], "test did not reach mirror writer gap")
        if kind == "irq":
            fx.put(cpu, "c1_irq_restore", bytes(hardware[3:7]))
            cpu.assert_int(0x20)
        else:
            cpu.nmi_pending = True
        cpu.step()
        sr.require(cpu.pc != pc, "interrupt did not enter")
        writes = []
        for _ in range(300):
            if (cpu.pc, cpu.sp) == (pc, sp):
                break
            output = native.dat_output(cpu)
            if output:
                writes.append(output)
            cpu.step()
        else:
            raise ValueError("interrupt did not return")
        sr.require(tuple(getattr(cpu, name) for name in native.REGISTERS) == registers,
                   "interrupt changed foreground registers or IFF")
        if kind == "irq":
            sr.require(native.hw(cpu) == hardware and native.mirrors(cpu) == mirrors, "forced IRQ restore mismatch")
            sr.require([slot for slot, _ in writes if 3 <= slot <= 6] == [3,4,5,6,3,4,5,6],
                       "IRQ did not force both CODE and DATA")
        else:
            sr.require(not writes and native.hw(cpu) == hardware and native.mirrors(cpu) == mirrors,
                       "NMI disturbed pending map")
        fired.append({"page": page, "pc": pc, "sp": sp, "writes": writes})

    if site == "sr_map_data6_out":
        fx.dynamic(z, 1, fx.first_view, hook=interrupt)
        sr.require(native.hw(z)[6] == 0xA6, "DATA map did not finish")
        fx.dynamic(z, 2, fx.first_view)
    elif site == "sr_map_code3_out":
        fx.word(z, "c1_payload", 0x8000)
        fx.run(z, "c1_round", "c1_round_done", hook=interrupt)
    else:
        fx.request(z, 1, owner=fx.addr("c1_owner"), size=64, hook=interrupt)
    sr.require(len(fired) == 1 and native.hw(z)[:8] == fx.spec["system"], "interrupt or predecessor missing")
    return fired[0]


def asynchronous(fx, kind):
    return {site: interrupt_probe(fx, kind, site, slot) for site, slot in
            (("sr_map_code3_out", 3), ("sr_map_data6_out", 6), ("copy_dst_out", 6))}


def working_public(fx):
    z = fx.ready(False)
    fx.put(z, "_process_home", bytes(fx.spec["working"]))
    image = fx.addr("_process_home")
    fx.word(z, "_kos_dat_running", image)
    z.phys[native.CACHED:native.CACHED + 2] = image.to_bytes(2, "little")
    at = (fx.spec["system"][5] << 13) + 256 + 37
    z.phys[at:at+8] = b"\x00\x41" + bytes(6)
    fx.call(z, "_kos_view_home")
    view = bytearray(row(1, 2, 0, 12, 0xA6))
    fx.put(z, "_kos_view_page", 0x8f)
    page = 0x8f * native.PAGE
    z.phys[page:page+native.PAGE] = bytes(native.PAGE)
    z.phys[page+256:page+268] = view[:1] + view[2:]
    fx.run(z, "c1_working", "c1_working_done", stack_check=False)
    z.iff1 = z.iff2 = True
    initial = native.hw(z)
    stack_pages = set()

    def public_stack(cpu, _page):
        if cpu.sp >= fx.addr("kos_map_stack"):
            sr.require(fx.addr("kos_map_stack") <= cpu.sp <= fx.addr("kos_map_stack_top") and
                       cpu.mapper.physical(cpu.sp) >> 13 == 0xff, "public gate lost common stack")
            stack_pages.add(0xff)
        else:
            sr.require(cpu.mapper.dat_bank == 1 and
                       cpu.mapper.physical(cpu.sp) >> 13 == 0x92, "public gate lost working return word")
            stack_pages.add(0x92)

    z.hl = 0x0101
    opened = fx.call(z, "kos_view_entry", hook=public_stack)
    sr.require(not z.f & 1 and native.hw(z)[12] == 0xA6 and native.hw(z)[1:3] == initial[1:3],
               "public DATA open lost application or nucleus residency")
    z.hl = 0x0201
    closed = fx.call(z, "kos_view_entry", hook=public_stack)
    sr.require(stack_pages == {0x92, 0xff}, "public gate did not traverse both stack backings")
    sr.require(not z.f & 1 and native.hw(z) == initial, "public DATA close failed to restore")
    fx.run(z, "c1_system", "c1_system_done")
    z.sp = fx.addr("kos_system_stack_top")
    fx.view(z, fx.first_view, row(0x89, 1, 33, 3, *fx.spec["overlays"]["_MANAGER"]))
    cookie, _ = fx.dynamic(z, 3, fx.first_view)
    fx.put(z, "c1_buffer", struct.pack("<HH", 64, 0))
    z.hl = fx.addr("c1_buffer")
    fx.call(z, "_kos_xmem_alloc")
    app_handle = int.from_bytes(fx.data(z, "c1_sys_result", 2), "little")
    sr.require(fx.data(z, "c1_sys_status") == b"\0" and app_handle == 1 and
               fx.object(z, app_handle)[:4] == b"\1\1\1\1",
               "application object escaped its PID and slot range")
    fx.dynamic(z, 4, cookie)
    fx.request(z, 2, expected=app_handle, error=2)
    return {"open": opened, "close": closed, "application_object": app_handle,
            "stack_pages": sorted(stack_pages)}


def equivalent_code(fx):
    timings = {}
    for name, enabled, wrap in (("enabled", True, False), ("pre-disabled", False, False),
                                ("generation-wrap", True, True)):
        z = fx.ready(enabled)
        before = fx.mapping_state(z)
        fx.word(z, "c1_payload", 0x8000)
        if wrap:
            fx.put(z, "sr_code_frames", 7 << 3)
        result = fx.run(z, "c1_round", "c1_round_done")
        sr.require(result["t"] <= 833 and result["masked"] == (0 if enabled else result["t"]),
                   f"CODE or masking regression: {result}")
        sr.require(fx.data(z, "c1_marker") == b"\xA1" and fx.mapping_state(z) == before,
                   "equivalent CODE path lost backing")
        timings[name] = result
    return timings


def negative_layout(fx):
    tests = ((dict(fx.areas, _MANAGER=(0x15000, 8)), fx.s, "linked area"),
             (fx.areas, dict(fx.s, sr_code_frames=0x55F6), "low-byte boundary"),
             (fx.areas, dict(fx.s, sr_views_end=fx.s["sr_views"] + 4), "view table"),
             (fx.areas, dict(fx.s, _kos_xmem_system_manage=0x26000), "outside _MANAGER"),
             (fx.areas, dict(fx.s, kos_system_stack_top=0x5C01), "stack extent"))
    for areas, symbols, error in tests:
        try:
            layout(areas, symbols, fx.spec, fx.counts)
        except ValueError as exc:
            sr.require(error in str(exc), str(exc))
        else:
            raise ValueError("unadmitted link passed layout check")
    wrong_peer = bytes([1]) + fx.boot_rows[1:]
    forged_count = fx.objects[:3] + bytes([17]) + fx.objects[4:]
    for bindings, objects, error in ((wrong_peer, fx.objects, "wrong linked manager CODE"),
                                     (fx.boot_rows, forged_count, "invalid boot object")):
        try:
            providers(bindings, objects, fx.spec, fx.counts)
        except ValueError as exc:
            sr.require(error in str(exc), str(exc))
        else:
            raise ValueError("unadmitted provider passed")
    return {"refused": len(tests) + 2}


CASES = {
    "bootstrap": bootstrap,
    "ready-refusal": ready_refusal,
    "code-data-nesting": nest,
    "native-refusals": native_refusals,
    "retained-continuation": continuation,
    "manager-evicted": manager_evicted,
    "object-replacement": replacement,
    "object-refusals": object_refusals,
    "manager-stack-request": stack_request,
    "copy-restoration": copy_restoration,
    "irq-forced": lambda fx: asynchronous(fx, "irq"),
    "nmi-unmapped": lambda fx: asynchronous(fx, "nmi"),
    "working-public-view": working_public,
    "equivalent-code": equivalent_code,
    "negative-linked-layout": negative_layout,
}
