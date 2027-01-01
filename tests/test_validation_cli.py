#!/usr/bin/env python3
"""validator CLIs reject malformed maps, HEX and recovery stores."""
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import ihx
import mapcheck

MEMORY = ROOT / "platform/zephyr80/private/memory.inc"
RESIDENCY = ROOT / "config/residency.json"
BUILD = ROOT / "build"


def record(addr, data, kind=0):
    raw = bytes([len(data), addr >> 8, addr & 255, kind]) + bytes(data)
    return ":" + raw.hex().upper() + "%02X" % (-sum(raw) & 255)


def encode(mem):
    lines, upper = [], None
    for addr, value in sorted(mem.items()):
        if addr >> 16 != upper:
            upper = addr >> 16
            lines.append(record(0, [upper >> 8, upper & 255], 4))
        lines.append(record(addr & 65535, [value]))
    return "\n".join(lines + [":00000001FF"]) + "\n"


class ValidatorCLI(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="cli-")
        self.addCleanup(self.tmp.cleanup)
        self.directory = Path(self.tmp.name)
        self.map = (BUILD / "konaos.map").read_text()
        self.hex = (BUILD / "konaos.ihx").read_text()
        self.store = (BUILD / "sys/recovery.romfs").read_bytes()
        self.output = self.directory / "image.bin"

    def symbol(self, name, value=None):
        pattern = r"^\s*[0-9A-Fa-f]{8}\s+" + re.escape(name) + r"\s+.*$"
        replacement = "" if value is None else "     %08X  %s fixture" % (value, name)
        self.map, count = re.subn(pattern, replacement, self.map, flags=re.M)
        self.assertEqual(count, 1, name)

    def byte(self, addr, value):
        mem = ihx.parse_ihx(self.hex, top=0x100000)
        if value is None:
            mem.pop(addr)
        else:
            mem[addr] = value
        self.hex = encode(mem)

    def run_tool(self, tool):
        map_path, hex_path, store = (self.directory / n for n in ("fixture.map", "fixture.ihx", "recovery.romfs"))
        map_path.write_text(self.map)
        hex_path.write_text(self.hex)
        if self.store is not None:
            store.write_bytes(self.store)
        receipt_path = self.directory / "placement.json"
        receipt = json.loads((BUILD / "konaos.checked.json").read_text())
        if map_path.read_bytes() != (BUILD / "konaos.map").read_bytes() or self.hex != (BUILD / "konaos.ihx").read_text() or self.store != (BUILD / "sys/recovery.romfs").read_bytes():
            # Synthetic vector/store controls check the packer's next
            # boundary after link identity. Generation admission has its
            # own unchanged/changed-link integration controls.
            for key in ("driver_order", "driver_generation", "driver_blobs"):
                receipt.pop(key)
            receipt["artifacts"] = {
                name: hashlib.sha256(value.encode()).hexdigest()
                for name, value in (("fixture.ihx", self.hex), ("fixture.map", self.map))}
        receipt_path.write_text(json.dumps(receipt))
        for rel in BUILD.glob("*.rel"):
            (self.directory / rel.name).symlink_to(rel)
        args = [str(hex_path), str(map_path), str(store), str(self.output), str(MEMORY),
                str(receipt_path)]
        return subprocess.run([sys.executable, str(ROOT / "tools/pack_image.py"), *args],
                              text=True, capture_output=True)

    def rejects(self, pattern, tool="pack_image"):
        if tool == "mapcheck":
            areas, symbols = mapcheck.parse_map(self.map)
            constants = json.loads((BUILD / "placement.json").read_text())["constants"]
            with self.assertRaisesRegex(mapcheck.MapError, pattern):
                mapcheck.check_reservations(areas, symbols, constants, constants)
        else:
            result = self.run_tool(tool)
            self.assertNotEqual(result.returncode, 0, result.stdout)
            self.assertRegex(result.stderr, pattern)
        self.assertFalse(self.output.exists())


class TestValidatorCLISuccess(ValidatorCLI):
    def test_valid_map_passes_the_linked_reservation_checks(self):
        areas, symbols = mapcheck.parse_map(self.map)
        constants = json.loads((BUILD / "placement.json").read_text())["constants"]
        mapcheck.check_reservations(areas, symbols, constants, constants)
        mapcheck.check_table_sizes(symbols, ROOT)

    def test_valid_image_passes_packer(self):
        result = self.run_tool("pack_image")
        self.assertEqual(result.returncode, 0, result.stderr)
        built, packed = (BUILD / "konaos.bin").read_bytes(), self.output.read_bytes()
        # The label in the header names the commit; this run gives none.
        self.assertEqual(packed[:0xE0] + packed[0x100:], built[:0xE0] + built[0x100:])
        self.assertEqual(packed[0xE0:0xEE], built[0xE0:0xEE])
        self.assertIn("524288 bytes", result.stdout)
        self.assertIn("ROM pages 17h-", result.stdout)


class TestMapcheckRejections(ValidatorCLI):
    def test_common_section_leaves_region(self):
        self.symbol("s__COMMON", 0xDF00)
        self.rejects("common code|outside the common region", "mapcheck")

    def test_common_section_overlaps_reserved_memory(self):
        self.symbol("s__COMMON_DATA", 0xEF00)
        self.rejects("reserved common memory", "mapcheck")

    def test_common_section_overlaps_stack(self):
        self.symbol("l__COMMON", 0x900)
        self.rejects("overlaps common data/stack", "mapcheck")

    def test_gate_not_in_common(self):
        self.symbol("kos_syscall_entry", 0x3000)
        self.rejects("kos_syscall_entry must lie in common code", "mapcheck")

    def test_mapping_path_outside_common(self):
        for name in ("kos_dat_restore", "kos_dat_load_working", "kos_dat_enter",
                     "kos_dat_gate_close", "_kos_process_launch", "_kos_process_resume", "kos_view_entry", "kos_map_back"):
            with self.subTest(name=name):
                original = self.map
                self.symbol(name, 0x3000)
                self.rejects(name + " must lie in common code", "mapcheck")
                self.map = original

    def test_gate_registers_and_running_home_are_eight_byte_spans(self):
        _, symbols = mapcheck.parse_map(self.map)
        for name in ("_kos_gate_abi", "_process_home"):
            with self.subTest(name=name):
                bad = dict(symbols)
                bad[name] += 1
                with self.assertRaisesRegex(mapcheck.MapError, name):
                    mapcheck.check_table_sizes(bad, ROOT)

    def test_fixed_section_overlaps_reserved_stacks(self):
        syms = ihx.parse_map_symbols(self.map)
        self.symbol("l__DATA", syms["kos_driver_stack"] - syms["s__DATA"] + 1)
        self.rejects("reserved driver/ISR stacks", "mapcheck")

    def test_all_six_stack_pairs_are_required(self):
        for name in ("kos_gate_stack", "kos_map_stack", "kos_driver_copy_stack",
                     "kos_driver_stack", "irq_isr_stack", "irq_transition_stack"):
            for suffix in ("", "_top"):
                with self.subTest(name=name + suffix):
                    original = self.map
                    self.symbol(name + suffix)
                    self.rejects(name + ".*complete stack pair", "mapcheck")
                    self.map = original

    def test_reversed_stack_pair_is_refused(self):
        syms = ihx.parse_map_symbols(self.map)
        self.symbol("kos_map_stack_top", syms["kos_map_stack"] - 1)
        self.rejects("kos_map_stack stack has no positive byte extent", "mapcheck")

    def test_all_stack_sizes_are_checked(self):
        syms = ihx.parse_map_symbols(self.map)
        for name in ("kos_gate_stack", "kos_map_stack", "kos_driver_copy_stack",
                     "kos_driver_stack", "irq_isr_stack", "irq_transition_stack"):
            with self.subTest(stack=name):
                original = self.map
                self.symbol(name + "_top", syms[name + "_top"] - 1)
                self.rejects("stack.*(bytes|size)", "mapcheck")
                self.map = original

    def test_gate_stack_size_inconsistent(self):
        syms = ihx.parse_map_symbols(self.map)
        self.symbol("kos_gate_stack_top", syms["kos_gate_stack_top"] - 1)
        self.rejects("stack|bytes", "mapcheck")

    def test_irq_transition_stack_wrong_size(self):
        syms = ihx.parse_map_symbols(self.map)
        self.symbol("irq_transition_stack_top", syms["irq_transition_stack_top"] - 1)
        self.rejects("stack|bytes", "mapcheck")

    def test_irq_isr_stack_wrong_size(self):
        syms = ihx.parse_map_symbols(self.map)
        self.symbol("irq_isr_stack", syms["irq_isr_stack"] + 1)
        self.rejects("stack|bytes", "mapcheck")


class TestPackerRejections(ValidatorCLI):
    def test_without_checked_placement_packer_refuses_to_write(self):
        result = subprocess.run([sys.executable, str(ROOT / "tools/pack_image.py"),
                                 str(BUILD / "konaos.ihx"), str(BUILD / "konaos.map"),
                                 str(BUILD / "sys/recovery.romfs"), str(self.output), str(MEMORY)],
                                capture_output=True, text=True)
        self.assertEqual(result.returncode, 2)
        self.assertIn("checked-placement.json", result.stderr)
        self.assertFalse(self.output.exists())

    def test_out_of_region_byte(self):
        self.byte(0xA000, 0)
        self.rejects("no checked contribution")

    def test_bad_stub_target(self):
        self.byte(0x31, ihx.parse_ihx(self.hex, top=0x100000)[0x31] ^ 1)
        self.rejects("RST 30h vector byte")

    def test_vector_symbol_missing(self):
        self.symbol("_kos_rst30_vector")
        self.rejects("_kos_rst30_vector")

    def test_vector_wrong_address(self):
        self.symbol("_kos_rst30_vector", 0x40)
        self.rejects("expected 0030h")

    def test_vector_wrong_size(self):
        self.symbol("_kos_rst30_end", 0x35)
        self.rejects("exactly 3 bytes")

    def test_conflicting_records(self):
        self.hex = self.hex.replace(":00000001FF", record(0, [0, 0], 4) + "\n" + record(0, [0]) + "\n:00000001FF")
        self.rejects("conflicting content")

    def test_bad_checksum(self):
        line, rest = self.hex.split("\n", 1)
        self.hex = line[:-2] + ("01" if line[-2:] == "00" else "00") + "\n" + rest
        self.rejects("checksum mismatch")

    def test_im2_page_misaligned(self):
        self.symbol("irq_vector_page", 0xFD01)
        self.rejects("irq_vector_page is not at FD00h")

    def test_broken_ff_guard(self):
        self.byte(0xFDFF, ihx.parse_ihx(self.hex, top=0x100000)[0xFDFF] ^ 1)
        self.rejects(r"word_at\(FDFFh\)")

    def test_reset_vector_missing(self):
        self.byte(0, None)
        self.rejects("reset vector")

    def test_missing_recovery_romfs(self):
        self.store = None
        self.rejects("recovery.romfs")

    def test_oversized_recovery_romfs(self):
        self.store = bytes(0x4A001)
        self.rejects("capacity 303104")
