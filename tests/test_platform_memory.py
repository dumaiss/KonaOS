"""Declaration-contract checks for the Zephyr-80 physical memory layout.

These tests validate paired constants and documented reservations. They do not
model DAT writes, simulate memory accesses, or qualify hardware behavior.
"""

import os
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

from maptools import evaluate, parse_asm_inc, parse_c_header

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PAIRS = (
    ("platform/zephyr80/public/hardware.h",
     "platform/zephyr80/public/hardware.inc"),
    ("platform/zephyr80/private/memory.h",
     "platform/zephyr80/private/memory.inc"),
)
ALL_PAIRS = PAIRS + (
    ("platform/zephyr80/private/irq.h",
     "platform/zephyr80/private/irq.inc"),
)


def constants(pair):
    c_rel, asm_rel = pair
    c = parse_c_header(os.path.join(ROOT, c_rel))
    asm = parse_asm_inc(os.path.join(ROOT, asm_rel))
    return ({name: evaluate(value, c) for name, value in c.items()},
            {name: evaluate(value, asm) for name, value in asm.items()})


class TestPlatformMemoryDeclarations(unittest.TestCase):
    def test_full_constant_name_sets_and_values_match(self):
        for pair in ALL_PAIRS:
            with self.subTest(pair=pair):
                c, asm = constants(pair)
                self.assertTrue(c)
                self.assertTrue(asm)
                self.assertEqual(set(c), set(asm))
                self.assertEqual(c, asm)

    def test_declared_physical_regions_partition_full_byte_page_space(self):
        hardware, _ = constants(PAIRS[0])
        regions = (
            (hardware["KOS_DAT_ROM_FIRST"], hardware["KOS_DAT_ROM_PAGES"]),
            (hardware["KOS_DAT_PMA_FIRST"], hardware["KOS_DAT_PMA_PAGES"]),
            (hardware["KOS_DAT_SRAM_FIRST"], hardware["KOS_DAT_SRAM_PAGES"]),
        )
        cursor = 0
        for first, count in regions:
            self.assertEqual(first, cursor)
            self.assertGreater(count, 0)
            cursor += count
        self.assertEqual(cursor, 0x100)  # wider end-exclusive page boundary
        self.assertEqual(regions, ((0x00, 0x40), (0x40, 0x40), (0x80, 0x80)))
        self.assertEqual(hardware["KOS_DAT_PAGE_MASK"], 0xFF)
        shift = hardware["KOS_DAT_PAGE_SHIFT"]
        byte_extents = tuple((first << shift, (first + count) << shift)
                             for first, count in regions)
        self.assertEqual(byte_extents, ((0x000000, 0x080000),
                                        (0x080000, 0x100000),
                                        (0x100000, 0x200000)))

    def test_logical_and_rom_contract_values_are_preserved(self):
        hardware, _ = constants(PAIRS[0])
        memory, _ = constants(PAIRS[1])
        self.assertEqual((hardware["KOS_DAT_ENTRIES"],
                          hardware["KOS_DAT_PAGE_SHIFT"],
                          hardware["KOS_DAT_PAGE_SIZE"]), (8, 13, 0x2000))
        self.assertEqual((hardware["KOS_DAT_ROM_FIRST"],
                          hardware["KOS_DAT_ROM_PAGES"]), (0, 0x40))
        self.assertEqual((memory["KOS_ROM_IMAGE_SIZE"],
                          memory["KOS_ROM_IMAGE_PAGES"],
                          memory["KOS_ROMFS_FIRST_PAGE"],
                          memory["KOS_ROMFS_PAGE_COUNT"],
                          memory["KOS_ROMFS_CAPACITY"]),
                         (0x80000, 8, 8, 36, 0x48000))

    def test_reservation_census_is_unique_and_leaves_120_gross_pages(self):
        memory, _ = constants(PAIRS[1])
        system = memory["KOS_SYSTEM_PAGE0"]
        nucleus_first = memory["KOS_NUCLEUS_FIRST_PAGE"]
        cold_first = memory["KOS_COLD_FIRST_PAGE"]
        cold_pages = memory["KOS_COLD_SETS"] * 2
        common = memory["KOS_COMMON_PAGE"]
        reserved = [system, nucleus_first, nucleus_first + 1]
        reserved.extend(range(cold_first, cold_first + cold_pages))
        reserved.append(common)

        self.assertEqual(len(reserved), len(set(reserved)))
        self.assertEqual(reserved, [0x80, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0xFF])
        eligible = set(range(0x80, 0x100)) - set(reserved)
        self.assertEqual(len(eligible), 120)
        self.assertEqual((min(eligible), max(eligible)), (0x87, 0xFE))

    def test_a15_selection_and_alias_declarations(self):
        hardware, _ = constants(PAIRS[0])
        self.assertEqual(hardware["KOS_DAT_ENTRY_SELECT_MASK"], 0x8000)
        self.assertEqual(hardware["KOS_DAT_ADDRESS_ALIAS_MASK"], 0x7F00)
        self.assertEqual(hardware["KOS_DAT_CONTROL_PORT"] & 0xFF, 0x0F)
        self.assertEqual(hardware["KOS_DAT_CONTROL_PORT"] &
                         hardware["KOS_DAT_ENTRY_SELECT_MASK"],
                         hardware["KOS_DAT_ENTRY_SELECT_MASK"])
        self.assertEqual(hardware["KOS_DAT_ADDRESS_ALIAS_MASK"] & 0x80FF, 0)


if __name__ == "__main__":
    unittest.main()
