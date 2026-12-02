"""The real-time instruments: the simulator core's profiler, and a short
run of the real-time workload (tests/realtime_baseline.py).

The profiler cases run a few instructions on a bare Mk2 board.  The
workload case needs the WoH build: build
../WestOfHouse/app (or $WOH_RT_APP) with `make`
against the Mk2 SDK, and the Mk2 image.  It runs the title, the startup
and one turn, and checks that every counter is produced and that the
accounts close; it pins no timing.
"""
import os
from pathlib import Path
import sys
import unittest

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from simcore.core import Profile, MASK_OWNER_NMI  # noqa: E402
from z80sim import Z80, StopSet  # noqa: E402

ROOT = HERE.parent
APP = Path(os.environ.get('WOH_RT_APP', ROOT.parent / 'WestOfHouse/app'))
MAP = APP / 'build/target/user/woh/woh.map'
IMAGE = ROOT / 'build-mk2/konaos-mk2.bin'


def board(code, at=0x0100):
    """A Mk2 board with its system bank on SRAM pages 40h-47h, `code` at
    `at`, a RETN at 0066h and SP at 8000h."""
    z = Z80(b'', b'', board='mk2')
    for i in range(8):
        z.mapper.entries[i] = 0x40 + i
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
        self.assertEqual(int(n[0x40 * 0x2000 + 0x0103]), 10)       # DJNZ ten times
        # One masked section, owned by the DI, closed by the EI.
        self.assertEqual(prof.state.mask_sections, 1)
        self.assertEqual(int(mask_n[0x40 * 0x2000 + 0x0100]), 1)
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


def woh_build():
    if not IMAGE.is_file():
        return 'build the Mk2 image first: make BOARD=mk2'
    if not MAP.is_file():
        return 'build the WoH app: make -C %s' % APP
    return None


@unittest.skipIf(woh_build() is not None, woh_build() or '')
class TestWorkload(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        import realtime_baseline as rb
        cls.rb = rb
        # One turn after a second of input wait (the scene loader's steps).
        cls.w, cls.out = rb.run_workload(APP, short=True, idle=1.0)

    def test_phases_and_their_accounts(self):
        out = self.out
        self.assertEqual([p['name'] for p in out['phases']], ['title', 'startup', 'idle-look', 'look'])
        for p in out['phases']:
            self.assertEqual(p['bucket_sum'], p['tstates'], p['name'])
            self.assertEqual(set(p['buckets']), set(self.rb.CONTEXTS) |
                             {'crossings', 'nmi', 'irq', 'idle'})
        look = out['phases'][-1]
        self.assertEqual(look['state']['commands'], 1)
        self.assertEqual(look['state']['room'], 180)

    def test_idle_phase_runs_the_scene_loader(self):
        idle = self.out['idle']
        self.assertEqual(idle['seconds'], 1.0)
        self.assertEqual([p['name'] for p in idle['phases']], ['idle-look'])
        self.assertGreater(idle['phases'][0]['scene_step_calls'][0], 0)
        self.assertEqual(self.out['changes'], [])   # look stays at (180, 1)

    def test_ring_and_rt_counters(self):
        look = self.out['phases'][-1]
        self.assertGreater(look['nmi'], 0)
        self.assertIsNotNone(look['underrun_pages'])
        self.assertIsNotNone(look['ring_min'])
        self.assertIsNotNone(look['expected_ticks'])
        self.assertGreater(look['services'], 0)
        self.assertIn('count', self.out['totals']['lost_ticks'])

    def test_gaps_masked_profile_and_ledger(self):
        turns = self.out['turns']
        gaps = turns['service_gaps']
        for key in ('count', 'max_ms', 'p99_ms', 'histogram', 'causes'):
            self.assertIn(key, gaps)
        self.assertGreater(gaps['count'], 0)
        self.assertIn('worst', turns['masked'])
        self.assertTrue(turns['profile'])
        kinds = {row['kind'] for row in turns['ledger']}
        self.assertTrue(any(k.startswith('CALL ') for k in kinds), kinds)
        self.assertTrue(any(k.startswith('VIEW ') for k in kinds), kinds)
        self.assertTrue(any(k.startswith('veneer') for k in kinds), kinds)
        self.assertIsNotNone(turns['music_reads'])


if __name__ == '__main__':
    unittest.main()
