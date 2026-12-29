"""The simulator's flash chip: an SST39SF040 erased and written by Z80 code."""

import unittest

from tests.z80sim import Z80

RAM = 0x100000
ROUTINE = 0x2000            # logical, entry 1
FLASH = 0x6000              # logical, entry 3: the page under test
UNLOCK2 = 0x9555            # entry 4: flash page 2, 5555h
UNLOCK1 = 0xAAAA            # entry 5: flash page 1, 2AAAh


def write(address, value):
    """ld a,#value; ld (address),a"""
    return bytes((0x3E, value, 0x32, address & 0xFF, address >> 8))


def command(*tail):
    return (write(UNLOCK2, 0xAA) + write(UNLOCK1, 0x55) +
            b"".join(write(*item) for item in tail))


# ld hl,#address; wait: ld a,(hl); xor a,(hl); and a,#40h; jr nz,wait
def toggle_wait(address=FLASH):
    return bytes((0x21, address & 0xFF, address >> 8,
                  0x7E, 0xAE, 0xE6, 0x40, 0x20, 0xFA))


ERASE = command((UNLOCK2, 0x80)) + command((FLASH, 0x30))
HALT = b"\x76"


class FlashChipTests(unittest.TestCase):
    def machine(self, code, rom=None, page=0x10, mapped=True):
        rom = bytes(rom) if rom is not None else bytes(512 * 1024)
        z = Z80(rom, b"")
        z.phys[RAM + 0x2000:RAM + 0x2000 + len(code)] = code
        for entry, value in enumerate((0x80, 0x81, 0x82, page, 0x02, 0x01,
                                       0x86, 0x87)):
            z.mapper.entries[entry] = value
        z.mapper.dat_bank = 0
        z.mapper.map_enable = 1 if mapped else 0
        z.pc = ROUTINE
        return z

    def finish(self, z):
        reason, _ = z.run(2000000, halt=True)
        self.assertEqual("halt", reason)
        return z

    def test_erase_and_program(self):
        z = self.finish(self.machine(
            ERASE + toggle_wait() + command((UNLOCK2, 0xA0),
                                            (FLASH + 5, 0x42)) +
            toggle_wait() + HALT))
        base = 0x10 << 13
        block = bytearray(b"\xFF" * 4096)
        block[5] = 0x42
        self.assertEqual(bytes(block), bytes(z.phys[base:base + 4096]))
        # Its neighbours keep their contents.
        self.assertEqual(0, z.phys[base - 1])
        self.assertEqual(0, z.phys[base + 4096])
        self.assertEqual((1, 1, 0), (z.flash.programs, z.flash.erases,
                                     z.flash.faults))
        self.assertGreaterEqual(z.tstates, 250000 + 200)

    def test_program_only_clears_bits(self):
        rom = b"\x0F" * (512 * 1024)
        z = self.finish(self.machine(
            command((UNLOCK2, 0xA0), (FLASH, 0x35)) + toggle_wait() + HALT,
            rom))
        self.assertEqual(0x05, z.phys[0x10 << 13])
        self.assertEqual(1, z.flash.faults)

    def test_plain_writes_and_pass_mode_change_nothing(self):
        z = self.finish(self.machine(write(FLASH, 0x55) +
                                     write(UNLOCK2, 0xAA) + HALT))
        self.assertEqual(bytes(512 * 1024), bytes(z.phys[:512 * 1024]))
        z = self.machine(b"", mapped=False)
        for address, value in ((0x5555, 0xAA), (0x2AAA, 0x55),
                               (0x5555, 0xA0), (0x4000, 0x00)):
            z.wr(address, value)
        self.assertEqual(0, z.flash.programs)

    def test_identification(self):
        z = self.finish(self.machine(
            command((UNLOCK2, 0x90)) +
            bytes((0x2A, FLASH & 0xFF, FLASH >> 8)) +   # ld hl,(FLASH)
            write(FLASH, 0xF0) +
            bytes((0x3A, FLASH & 0xFF, FLASH >> 8)) + HALT))
        self.assertEqual((0xBF, 0xB7), (z.l, z.h))
        self.assertEqual(0, z.a)

    def test_power_cut(self):
        base = 0x10 << 13
        z = self.machine(ERASE + HALT)
        self.finish(z)
        cut = z.power_cut()
        self.assertNotEqual(b"\xFF" * 4096, bytes(cut[base:base + 4096]))
        self.assertEqual(0, cut[base - 1])
        # Once the chip has finished, nothing is lost.
        z._clock(250000)
        self.assertEqual(b"\xFF" * 4096,
                         bytes(z.power_cut()[base:base + 4096]))


if __name__ == "__main__":
    unittest.main()
