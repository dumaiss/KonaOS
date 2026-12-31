"""One KonaOS image starts from any place: flash page 0 after a reset, or
where the boot loader finds it, in flash or in SRAM (docs/boot.md)."""

import os
import re
import unittest

from tests.replay import ProductionConsoleReplay, ROOT, SYSTEM_MEMORY_INC
from tools import pack_image

PAGE = 0x2000
IMAGE = os.path.join(ROOT, "build", "konaos.img")
LAYOUT = pack_image.layout(SYSTEM_MEMORY_INC)
STORE = LAYOUT["KOS_ROMFS_FIRST_PAGE"]


class ImagePlaceTests(unittest.TestCase):
    def setUp(self):
        self.r = ProductionConsoleReplay.open("build", "konaos.bin")
        with open(IMAGE, "rb") as stream:
            self.image = stream.read()

    def enter(self, first):
        """The state the boot loader leaves: the first page of the image at
        address 0, the common page in SRAM, and I naming the first page."""
        noise = bytes((7 * n + 0x41) & 0xFF for n in range(0x2000)) * 64
        self.r.image = noise
        z = self.r.make_cpu(card=True)
        z.phys[first * PAGE:first * PAGE + len(self.image)] = self.image
        z.mapper.entries[0] = first
        z.mapper.entries[7] = 0xFF
        z.mapper.dat_bank, z.mapper.map_enable = 0, 1
        z.i = first
        return z

    def test_header(self):
        header = self.image[pack_image.HEADER:pack_image.HEADER_END]
        self.assertEqual((b"KonaOS", 1), (header[:6], header[6]))
        self.assertEqual(len(self.image), header[7] * PAGE)
        self.assertEqual(0, pack_image.crc16(self.image[:0x100]))
        self.assertEqual(int.from_bytes(header[8:10], "little"),
                         pack_image.crc16(self.image[0x100:]))
        with open(os.path.join(ROOT, "drivers/include/ioc_protocol.h")) as stream:
            level = re.search(r"IOC_HID_SERVICE_LEVEL (\d+)u", stream.read())
        self.assertEqual(int(level[1]), header[13])
        with open(os.path.join(ROOT, "abi/kos/version.h")) as stream:
            self.assertIn('KOS_VERSION "%d.%d.' % tuple(header[10:12]), stream.read())

    def free_pages(self, z):
        at = self.r.nucleus_address(self.r.syms["_kos_page_owner"])
        return [0x80 + n for n in range(128) if z.phys[at + n] == 0]

    def run_store_program(self, z, first):
        self.r.boot_to_shell(z)
        since = len(z.glyphs)
        z.hid.hid_queue.extend(b"/system/monitor.exe\r")
        self.r.run_to(z, "KonaOS monitor", since=since)
        base = first * PAGE
        self.assertEqual(self.image[STORE * PAGE:],
                         bytes(z.phys[base + STORE * PAGE:
                                      base + len(self.image)]))

    def test_reset_from_page_zero(self):
        z = self.r.make_cpu(card=True)
        self.run_store_program(z, 0)

    def test_flash_behind_the_loader_and_at_the_end(self):
        for first in (1, 0x3E - len(self.image) // PAGE):
            with self.subTest(first=first):
                self.run_store_program(self.enter(first), first)

    def test_sram_keeps_the_store_out_of_the_free_memory(self):
        flash = self.enter(1)
        self.r.boot_to_shell(flash)
        first = 0xFF - len(self.image) // PAGE
        z = self.enter(first)
        self.r.boot_to_shell(z)
        store = set(range(first + STORE, 0xFF))
        free = set(self.free_pages(z))
        self.assertFalse(free & store)
        # Only the store is lost to programs; the rest was copied and is free.
        self.assertEqual(set(self.free_pages(flash)) - store, free)
        # Whatever is written to the free memory, the store stays readable.
        for page in free:
            z.phys[page * PAGE:(page + 1) * PAGE] = b"\xA5" * PAGE
        since = len(z.glyphs)
        z.hid.hid_queue.extend(b"/system/monitor.exe\r")
        self.r.run_to(z, "KonaOS monitor", since=since)
        self.assertEqual(self.image[STORE * PAGE:],
                         bytes(z.phys[(first + STORE) * PAGE:0xFF * PAGE]))


if __name__ == "__main__":
    unittest.main()
