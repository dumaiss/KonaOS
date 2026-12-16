"""Recovery diagnostics through the production syscall gate and caller map."""
import struct

from tests.test_production_shell import ProductionShellCase
from z80sim import StopSet


class TestDiagnostics(ProductionShellCase):
    BLOCK = 0x1D00

    def invoke(self, z, selector, data=b"", block=None):
        at = self.BLOCK if block is None else block
        self.put(z, at, data)
        result, carry, _ = self.syscall(z, selector, at)
        return result, carry, z.a

    def test_current_map_ranges_records_and_refusals(self):
        z = self.start()
        self.idle(z)
        for address in (0x0100, 0x1800, 0xDFFF):
            with self.subTest(address=address):
                self.assertEqual(self.invoke(z, 0x29, struct.pack("<HB", address, 0xA6))[:2], (0, 0))
                self.assertEqual(self.invoke(z, 0x28, struct.pack("<H", address))[:2], (0xA6, 0))
        self.assertEqual(self.invoke(z, 0x28, bytes(2))[:2], (z.rd(0), 0))
        for selector, address in ((0x28, 0xE000), (0x29, 0x00FF), (0x29, 0xE000)):
            self.assertEqual(self.invoke(z, selector, struct.pack("<HB", address, 0x55)), (0, 1, 2))
        for selector, block in ((0x28, 0x1FFF), (0x29, 0x1FFE), (0x2D, 0x1FF8), (0x28, 0x00FF)):
            self.assertEqual(self.invoke(z, selector, block=block), (0, 1, 2))
        for selector in (0x25, 0x27, 0x2C):
            self.assertEqual(self.invoke(z, selector), (0, 1, 1))
        self.put(z, self.BLOCK - 1, bytes([0xA5]) * 11)
        self.assertEqual(self.invoke(z, 0x2D)[:2], (9, 0))
        self.assertEqual(z.rd(self.BLOCK - 1), 0xA5)
        self.assertEqual(z.rd(self.BLOCK + 9), 0xA5)
        record = bytes(z.rd(self.BLOCK + i) for i in range(9))
        self.assertEqual(record[:4], b"\x09\x02\x00\xe0")
        self.assertEqual(self.invoke(z, 0x04)[:2], (6, 0))
        self.assertEqual(z.rd(self.BLOCK + 3), z.mapper.entries[8])

    def test_diagnostics_follow_an_open_data_view(self):
        z = self.start()
        self.idle(z)
        # Give this disposable caller one DATA zone at logical page 2.
        pid = z.phys[self.nucleus(self.syms["_process_running_pid"])]
        zones = self.nucleus(self.syms["_kos_zone_state"]) + 8 * pid
        z.phys[zones:zones + 4] = bytes([0x4A, 0, 0, 0])
        handle, carry, _ = self.invoke(z, 0x20, struct.pack("<HH", 0x2000, 0))
        self.assertEqual(carry, 0)
        request = struct.pack("<HHBBH", handle, 0, 0, 1, 1) + bytes(4)
        view, carry, _ = self.invoke(z, 0x2E, request)
        self.assertEqual(carry, 0)
        home = z.mapper.entries[10]
        z.wr(0x1C00, 0xEF)  # RST 28h, OPEN
        z.pc, z.hl = 0x1C00, 0x0100 | view
        reason, _ = z.run(6000000, stops=StopSet([0x1C01]), check_first=False)
        self.assertEqual(reason, "stop")
        self.assertEqual(z.f & 1, 0)
        mapped = z.mapper.entries[10]
        self.assertNotEqual(mapped, home)
        untouched = z.phys[home * 0x2000]
        self.assertEqual(self.invoke(z, 0x29, struct.pack("<HB", 0x4000, 0x63))[:2], (0, 0))
        self.assertEqual(self.invoke(z, 0x28, struct.pack("<H", 0x4000))[:2], (0x63, 0))
        self.assertEqual(z.phys[mapped * 0x2000], 0x63)
        self.assertEqual(z.phys[home * 0x2000], untouched)
        self.assertEqual(z.mapper.entries[10], mapped)
