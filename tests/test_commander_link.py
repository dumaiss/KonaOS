"""Exercise the unchanged unpaced transfer under both scheduler launch modes."""
from pathlib import Path
import importlib.util
import unittest

path = Path(__file__).resolve().parents[1] / "UserSoftware/KonaCommander/tests/test_ui_sim.py"
spec = importlib.util.spec_from_file_location("kc_transfer", path)
kc = importlib.util.module_from_spec(spec)
spec.loader.exec_module(kc)


class CommanderLink(unittest.TestCase):
    def transfer(self, exclusive):
        class Observed(kc.CommanderTuiSmoke):
            verified = False

            def wait_for_input_loop(self, replay, z, bridge=None):
                queue = z.hid.hid_queue
                self.assertEqual(bytes(queue), b"/system/kc.exe\r")
                if exclusive:
                    queue.extendleft(reversed(b"exclusive "))
                self.assertIsNotNone(z.ctc)
                self.assertEqual((bridge.link.BYTE_TSTATES, bridge.link.FIFO_DEPTH), (868, 3))
                result = super().wait_for_input_loop(replay, z, bridge)
                pid = kc.process_here(replay, z)
                rows = {slot: replay.process_bytes(z, slot, 0, 81) for slot in range(32)}
                self.assertNotEqual(pid, self.shell)
                self.assertEqual({i for i, r in rows.items() if r[49]}, {pid, self.shell})
                shell, child = rows[self.shell], rows[pid]
                self.assertEqual((child[49], child[53], child[76]),
                                 (1, self.shell, pid if exclusive else 255))
                self.assertEqual((shell[49], shell[76]), (3 if exclusive else 4, 255))
                if exclusive:
                    self.assertNotEqual(child[58:62], bytes(4))
                    self.assertEqual(child[58:62], child[77:81])
                else:
                    self.assertEqual(shell[64], 0)
                self.assertEqual(replay.read(z, "_process_peers"), 0)
                self.verified = True
                return result

        case = Observed("test_copies_both_ways_over_the_held_link_without_pacing")
        # debug propagates assertion failures. Missing prerequisites are fatal here.
        try:
            case.debug()
        except unittest.SkipTest as reason:
            self.fail(str(reason))
        self.assertTrue(case.verified)

    def test_unpaced_held_link_ordinary(self):
        self.transfer(False)

    def test_unpaced_held_link_exclusive(self):
        self.transfer(True)
