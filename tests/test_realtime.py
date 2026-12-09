"""Standalone simulator profiler checks on a synthetic bare board."""
from pathlib import Path
import sys
import unittest

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from simcore.core import Profile, MASK_OWNER_NMI  # noqa: E402
from z80sim import Z80, StopSet  # noqa: E402

def board(code, at=0x0100):
    """A board with its system bank on SRAM pages 80h-87h, `code` at
    `at`, a RETN at 0066h and SP at 8000h."""
    z = Z80(b'', b'')
    for i in range(8):
        z.mapper.entries[i] = 0x80 + i
    z.mapper.dat_bank = 0
    z.mapper.map_enable = 1
    for i, b in enumerate(code):
        z.wr(at + i, b)
    z.wr(0x0066, 0xED)
    z.wr(0x0067, 0x45)
    z.pc, z.sp = at, 0x8000
    return z


class TestProfiler(unittest.TestCase):
    def test_every_step_is_charged_once(self):
        # DI; LD B,10; DJNZ $; EI; NOP; HALT
        z = board(bytes([0xF3, 0x06, 0x0A, 0x10, 0xFE, 0xFB, 0x00, 0x76]))
        z.iff1 = z.iff2 = True
        prof = Profile(z, 3).attach()
        prof.state.ctx = 2
        prof.state.enabled = 1
        start = z.tstates
        z.run(20, stops=StopSet([0x0107]))
        z.step()                                # the HALT
        for _ in range(5):
            z.step()                            # halted
        prof.state.enabled = 0
        t, n, mask_t, mask_n, mask_max = prof.arrays()
        total = z.tstates - start
        self.assertEqual(int(t.sum()) + sum(prof.state.idle_t) + sum(prof.state.accept_t), total)
        self.assertEqual(int(t[2].sum()), int(t.sum()))
        self.assertEqual(prof.state.idle_t[2], 5 * 4)
        self.assertEqual(int(n[0x80 * 0x2000 + 0x0103]), 10)       # DJNZ ten times
        # One masked section, owned by the DI, closed by the EI.
        self.assertEqual(prof.state.mask_sections, 1)
        self.assertEqual(int(mask_n[0x80 * 0x2000 + 0x0100]), 1)
        self.assertEqual(prof.state.mask_worst, prof.state.mask_total)
        self.assertGreater(prof.state.mask_total, 0)
        self.assertEqual(sum(sum(row) for row in prof.state.cls_t), int(t.sum()))

    def test_an_nmi_goes_to_its_own_context(self):
        # A loop: JR $
        z = board(bytes([0x18, 0xFE]))
        z.iff1 = z.iff2 = True
        prof = Profile(z, 1).attach()
        prof.state.enabled = 1
        z.rt_hz = 100000                        # a tick every 100 T-states
        z.run(400)
        prof.state.enabled = 0
        z.rt_hz = 0
        t = prof.arrays()[0]
        self.assertEqual(prof.state.nmi_takes, z.nmi_count)
        self.assertGreater(z.nmi_count, 0)
        # The NMI context holds the RETN at 0066h; the acceptance's 11
        # T-states each are its own account.
        self.assertEqual(int(t[prof.state.nmi_ctx].sum()), 14 * prof.state.nmi_takes)
        self.assertEqual(prof.state.accept_t[0], 11 * prof.state.nmi_takes)
        # Each NMI masks from its acceptance to its RETN.
        self.assertEqual(int(prof.arrays()[3][MASK_OWNER_NMI]), prof.state.nmi_takes)

    def test_upper_physical_endpoint_and_mask_owner_are_disjoint(self):
        z = board(b"")
        z.mapper.entries[7] = 0xFF
        z.pc = 0xFFFE
        z.wr(0xFFFE, 0xF3)       # DI at 1FFFFEh
        z.wr(0xFFFF, 0xFB)       # EI at 1FFFFFh
        z.iff1 = z.iff2 = True
        prof = Profile(z, 1).attach()
        prof.state.enabled = 1
        prof.cls[0x1FFFFF] = 3
        z.step()
        z.step()
        t, n, mask_t, mask_n, mask_max = prof.arrays()
        self.assertEqual(t.shape, (3, 0x200000))
        self.assertEqual(len(mask_t), 0x200001)
        self.assertEqual(MASK_OWNER_NMI, 0x200000)
        self.assertEqual((int(n[0x1FFFFE]), int(n[0x1FFFFF])), (1, 1))
        self.assertEqual(int(t[0, 0x1FFFFF]), 4)
        self.assertEqual(prof.state.cls_t[0][3], 4)
        self.assertEqual(int(mask_n[0x1FFFFE]), 1)
        self.assertEqual(int(mask_n[MASK_OWNER_NMI]), 0)
        self.assertEqual(int(mask_t[0x1FFFFE]), 8)
        self.assertEqual(int(mask_max[0x1FFFFE]), 8)

    def test_lookahead_into_pma_is_inspection(self):
        z = board(b"\x00", at=0x1FFF)  # NOP before a PMA window
        z.mapper.entries[1] = 0x40
        z.phys[0x80000] = 0xFB
        prof = Profile(z, 1).attach()
        prof.state.enabled = 1
        z.step()
        self.assertEqual(z.pc, 0x2000)
        with self.assertRaisesRegex(SystemExit, "PMA read"):
            z.step()

    def test_detached_costs_nothing(self):
        code = bytes([0x06, 0x05, 0x10, 0xFE, 0x76])
        plain = board(code)
        plain.run(100, halt=True)
        z = board(code)
        prof = Profile(z, 1).attach()
        prof.detach()
        z.run(100, halt=True)
        self.assertEqual((z.tstates, z.pc), (plain.tstates, plain.pc))
        self.assertEqual(int(prof.arrays()[0].sum()), 0)


if __name__ == '__main__':
    unittest.main()
