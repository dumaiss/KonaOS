#!/usr/bin/env python3
"""Host-side tests for the ROM image packer and layout contract.

Unit tests build synthetic Intel HEX / map inputs; integration tests check
the required artifacts under build/ (created by `make`).
Run with: make test
"""

import hashlib
import json
from pathlib import Path
import os
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, os.path.join(ROOT, "tools"))

import ihx  # noqa: E402
import pack_image  # noqa: E402

BUILD = Path(ROOT) / "build"
MEMORY = str(Path(ROOT) / "platform/zephyr80/private/memory.inc")


def ihx_record(addr, data, rectype=0x00):
    length = len(data)
    body = bytes([length, (addr >> 8) & 0xFF, addr & 0xFF, rectype]) + bytes(data)
    checksum = (-sum(body)) & 0xFF
    return ":%s%02X" % (body.hex().upper(), checksum)


def make_ihx(segments, eof=True):
    """segments: iterable of (addr, [bytes])"""
    lines = [ihx_record(addr, data) for addr, data in segments]
    if eof:
        lines.append(":00000001FF")
    return "\n".join(lines) + "\n"


class TestCommonSymbolLedger(unittest.TestCase):
    def test_object_boundaries_prefixes_and_aliases_count_each_byte_once(self):
        with tempfile.TemporaryDirectory() as tmp:
            first = os.path.join(tmp, "first.rel")
            second = os.path.join(tmp, "second.rel")
            with open(first, "w") as handle:
                handle.write("A _COMMON size 8 flags 0 addr 0\n"
                             "S entry Def00000002\n"
                             "S alias Def00000002\n"
                             "S end Def00000008\n"
                             "A _COMMON_DATA size 4 flags 0 addr 0\n"
                             "S state Def00000000\n")
            with open(second, "w") as handle:
                handle.write("A _COMMON size 3 flags 0 addr 0\n")
            text = ("0000E000 s__COMMON\n0000000B l__COMMON\n"
                    "0000E00B s__COMMON_DATA\n00000004 l__COMMON_DATA\n"
                    + first + " [ first ]\n" + second + " [ second ]\n")
            rows = pack_image.common_symbol_ledger(text)
            self.assertEqual(sum(row["bytes"] for row in rows), 15)
            linked_relative = pack_image.common_symbol_ledger(text.replace(tmp + os.sep, ""),
                                                              object_directory=Path(tmp))
            self.assertEqual([r | {"object": Path(r["object"]).name} for r in rows], linked_relative)
            self.assertEqual([(r["address"], r["bytes"], r["symbols"])
                              for r in rows],
                             [(0xE000, 2, []), (0xE002, 6, ["alias", "entry"]),
                              (0xE008, 0, ["end"]), (0xE00B, 4, ["state"]),
                              (0xE008, 3, [])])
            with self.assertRaisesRegex(ihx.LayoutError, "sizes disagree"):
                pack_image.common_symbol_ledger(text.replace(
                    "0000000B l__COMMON", "0000000C l__COMMON"))


class MinimalImageCase:
    """A minimal checked image with distinct CODE backing at one logical address."""
    def __init__(self):
        self.ihx = make_ihx([(0, [0xF3]), (0x30, [0xC3, 0xF0, 0xE0]),
                             (0x2000, [0xC9]), (0x6000, [0x42]),
                             (0xE0F0, [0xC9]), (0xFDFF, [0x30, 0xE1])])
        self.ihx = self.ihx.replace(':00000001FF',
            ihx_record(0, [0, 1], 4) + '\n' + ihx_record(0x6000, [0x43]) + '\n:00000001FF')
        self.map_text = ('00000030 _kos_rst30_vector\n00000033 _kos_rst30_end\n'
                         '0000E0F0 kos_syscall_entry\n0000FD00 irq_vector_page\n'
                         '0000FE00 irq_vector_guard\n0000E130 irq_ff_unexpected\n')
        self.store = b'KRFS' + bytes(12)

        self.placement = {
            "format": "kos-kernel-check/1",
            "areas": {"reset": [0, 0x33, "reset", "code"],
                      "core": [0x2000, 1, "core", "code"],
                      "policy": [0x6000, 1, "policy", "code"],
                      "manager": [0x16000, 1, "manager", "code"],
                      "common": [0xE0F0, 1, "common", "code"],
                      "vectors": [0xFDFF, 2, "common", "const"]},
            "rom_load": {name: {"slots": [slot], "pages": [page]}
                         for name, slot, page in (("reset", 0, 0), ("core", 1, 1),
                                                  ("policy", 3, 0x08), ("manager", 3, 0x0A),
                                                  ("common", 7, 7))},
        }

    def pack(self, stream=None, *, refresh=True):
        if refresh:
            self.placement["artifacts"] = {
                name: hashlib.sha256(value.encode()).hexdigest()
                for name, value in (("konaos.ihx", self.ihx), ("konaos.map", self.map_text))
            }
        return pack_image.pack(self.ihx, self.map_text,
                               self.store if stream is None else stream,
                               MEMORY, placement=self.placement)[0]


class TestSyntheticPacking(unittest.TestCase):
    def setUp(self):
        self.case = MinimalImageCase()

    def test_exact_image_size(self):
        self.assertEqual(len(self.case.pack()), 0x80000)

    def test_fill_bytes(self):
        image = self.case.pack()
        for addr in (0x33, 0x100, 0x5D00, 0x8000, 0xC000, 0xFF00, 0xFFFF,
                     0x10001, 0x2DFFF, 0x2E010, 0x7FFFF):
            self.assertEqual(image[addr], 0xFF, hex(addr))

    def test_overlaid_groups_have_distinct_physical_pages(self):
        image = self.case.pack()
        self.assertEqual(image[0x10000], 0x42)
        self.assertEqual(image[0x14000], 0x43)
        self.assertEqual(image[0x16000], 0xFF)

    def test_map_symbols_parsed(self):
        syms = ihx.parse_map_symbols(self.case.map_text)
        self.assertEqual(syms['kos_syscall_entry'], 0xE0F0)
        self.assertEqual(syms['irq_vector_page'], 0xFD00)

    def test_rst30_stub_verified(self):
        self.assertEqual(self.case.pack()[0x30:0x33], b'\xC3\xF0\xE0')

    def test_rst30_stub_bad_target_rejected(self):
        self.case.ihx = self.case.ihx.replace(ihx_record(0x30, [0xC3, 0xF0, 0xE0]),
                                             ihx_record(0x30, [0xC3, 0xF1, 0xE0]))
        with self.assertRaisesRegex(ihx.LayoutError, 'RST 30h vector byte'):
            self.case.pack()

    def test_rst30_stub_wrong_vector_rejected(self):
        self.case.map_text = self.case.map_text.replace('00000030', '00000040')
        with self.assertRaisesRegex(ihx.LayoutError, 'expected 0030h'):
            self.case.pack()

    def test_broken_ff_guard_rejected(self):
        self.case.ihx = self.case.ihx.replace(ihx_record(0xFDFF, [0x30, 0xE1]),
                                             ihx_record(0xFDFF, [0x31, 0xE1]))
        with self.assertRaisesRegex(ihx.LayoutError, r'word_at\(FDFFh\)'):
            self.case.pack()


class TestRecoveryPlacement(unittest.TestCase):
    def make_stream(self, size):
        return b'KRFS' + bytes((i * 7 + 3) & 255 for i in range(size - 4))

    def test_stream_is_placed_across_windows(self):
        stream = self.make_stream(0x4A000)
        image = MinimalImageCase().pack(stream)
        self.assertEqual(image[0x2E000:0x78000], stream)
        for page in range(0x17, 0x3C):
            offset = (page - 0x17) * 0x2000
            self.assertEqual(image[page * 0x2000:(page + 1) * 0x2000],
                             stream[offset:offset + 0x2000])
        self.assertEqual(image[0x78000:], b"\xFF" * 0x8000)

    def test_boot_pages_are_independent_of_the_recovery_stream(self):
        case = MinimalImageCase()
        # Only the header differs: it counts and checks the whole image.
        self.assertEqual(case.pack()[0x100:0x2E000],
                         case.pack(self.make_stream(0x3000))[0x100:0x2E000])

    def test_empty_or_short_stream_rejected(self):
        for stream, error in ((b'', 'empty'), (b'KRFS', 'shorter')):
            with self.subTest(stream=stream), self.assertRaisesRegex(ihx.LayoutError, error):
                MinimalImageCase().pack(stream)

    def test_capacity_excess_rejected(self):
        with self.assertRaisesRegex(ihx.LayoutError, 'capacity'):
            MinimalImageCase().pack(self.make_stream(0x4A001))


class TestOutOfRegionContent(unittest.TestCase):
    def test_copy_window_content_rejected(self):
        for address in (0xA000, 0xBFFF, 0xC000, 0xDFFF):
            case = MinimalImageCase()
            case.ihx = case.ihx.replace(':00000001FF',
                ihx_record(0, [0, 0], 4) + '\n' + ihx_record(address, [0]) + '\n:00000001FF')
            with self.subTest(address=address), self.assertRaisesRegex(ihx.LayoutError, 'no checked contribution'):
                case.pack()

    def test_missing_reset_vector_rejected(self):
        case = MinimalImageCase()
        case.ihx = case.ihx.replace(ihx_record(0, [0xF3]), '')
        with self.assertRaisesRegex(ihx.LayoutError, 'reset vector'):
            case.pack()


class TestCheckedPacking(unittest.TestCase):
    def setUp(self):
        self.case = MinimalImageCase()
        self.case.pack()

    def pack(self):
        return self.case.pack(refresh=False)

    def test_declared_physical_backing_preserves_recovery(self):
        image = self.pack()
        self.assertEqual((image[0x10000], image[0x14000]), (0x42, 0x43))
        self.assertEqual(image[0x2E000:0x2E010], self.case.store)

    def test_no_placement_cannot_pack(self):
        with self.assertRaisesRegex(ihx.LayoutError, "complete checked placement"):
            pack_image.pack(self.case.ihx, self.case.map_text, self.case.store, MEMORY)

    def test_partial_placement_audit_cannot_pack(self):
        self.case.placement["format"] = "kos-kernel-pending/1"
        with self.assertRaisesRegex(ihx.LayoutError, "complete checked placement"):
            self.pack()

    def test_stale_linked_identity_refused(self):
        self.case.ihx += "\n"
        with self.assertRaisesRegex(ihx.LayoutError, "does not identify this .ihx"):
            self.pack()

    def test_recovery_or_alias_backing_refused(self):
        for page in (0x3B, 0x0A):
            with self.subTest(page=page), self.assertRaisesRegex(ihx.LayoutError, "overlapping or unavailable"):
                self.case.placement["rom_load"]["policy"]["pages"] = [page]
                self.pack()


def read_checked_placement():
    return json.loads((BUILD / "konaos.checked.json").read_text())


class TestRealArtifacts(unittest.TestCase):
    def label(self):
        """The commit in the built header; it changes from build to build."""
        header = (BUILD / 'konaos.bin').read_bytes()[pack_image.HEADER:pack_image.HEADER_END]
        return header[14:30].rstrip(b"\0").decode("ascii")

    def test_artifacts_exist_and_match(self):
        image, facts = pack_image.pack((BUILD / 'konaos.ihx').read_text(),
            (BUILD / 'konaos.map').read_text(), (BUILD / 'sys/recovery.romfs').read_bytes(), MEMORY,
            placement=read_checked_placement(), label=self.label())
        self.assertEqual(image, (BUILD / 'konaos.bin').read_bytes())
        self.assertEqual(image[:facts['pages'] * 0x2000], (BUILD / 'konaos.img').read_bytes())
        self.assertEqual(len(image), 0x80000)
        self.assertEqual(facts['romfs_first_page'], 0x17)
        self.assertEqual(facts['romfs_capacity'], 0x4A000)

    def test_real_image_regions(self):
        image = (BUILD / 'konaos.bin').read_bytes()
        linked = ihx.parse_ihx((BUILD / 'konaos.ihx').read_text(), top=0x100000)
        geometry = pack_image.layout(MEMORY)
        owned = pack_image.placed_rom_bytes(linked, read_checked_placement(), geometry)
        stream = (BUILD / 'sys/recovery.romfs').read_bytes()
        start = geometry['KOS_ROMFS_FIRST_PAGE'] * geometry['KOS_ROMFS_WINDOW_SIZE']
        owned.update(enumerate(stream, start))
        expected = bytearray(b'\xff' * geometry['KOS_ROM_IMAGE_SIZE'])
        for address, value in owned.items():
            expected[address] = value
        pack_image.write_header(expected, image[pack_image.HEADER + 7], self.label())
        self.assertEqual(image, expected)
        self.assertEqual(image[0], 0xF3)


class TestNucleusLedgers(unittest.TestCase):
    def test_checked_driver_backing_has_an_owned_rom_aperture(self):
        checked = read_checked_placement()
        for role in ("driver_file", "driver_small", "driver_ui"):
            row = checked["providers"][role]["code"]
            self.assertEqual(len(row["pages"]), 2)
            self.assertEqual(checked["rom_load"][role]["slots"], [3, 4])

    def test_ledger_lines_match_the_built_image(self):
        reservations = read_checked_placement()["reservations"]
        rows = json.loads((BUILD / 'konaos.common.json').read_text())
        self.assertEqual(sum(row['bytes'] for row in rows), reservations['common_packed'])
        for start, end in reservations['stacks'].values():
            self.assertLess(start, end)

class TestCommonCeiling(unittest.TestCase):
    def test_pinned_values(self):
        self.assertEqual(pack_image.COMMON_CEILING, 3072)

    def test_common_usage_rejects_over_the_ceiling(self):
        symbols = {'s__COMMON': 0xE000, 'l__COMMON': 0x700,
                   's__COMMON_DATA': 0xE700, 'l__COMMON_DATA': 0x600}
        with self.assertRaisesRegex(ihx.LayoutError, 'ceiling'):
            pack_image.common_usage(symbols)

    def test_common_usage_accepts_at_the_ceiling(self):
        symbols = {'s__COMMON': 0xE000, 'l__COMMON': 0x600,
                   's__COMMON_DATA': 0xE600, 'l__COMMON_DATA': 0x600}
        self.assertEqual(pack_image.common_usage(symbols)[2], 3072)

    def test_production_ledger_carries_the_ceiling(self):
        packed = read_checked_placement()["reservations"]["common_packed"]
        self.assertLessEqual(packed, pack_image.COMMON_CEILING)
