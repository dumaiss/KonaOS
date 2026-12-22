"""Mapped ordinary EXE launches through the production desktop."""
from hashlib import sha256
from pathlib import Path
import unittest

from replay import read_symbols, v9958_screen
from tests.ui import desktop
from tests.test_production_shell import ProductionShellReplay
from tests import test_shm_app
from z80sim import SoundPeer

ENTER = b"\r"
F2 = b"\x1bOQ"
RIGHT = b"\x1b[C"
TAG = b"\x00KP" + bytes(9)


class Launch(unittest.TestCase):
    def setUp(self):
        self.d = desktop.Desktop()
        self.d.start(0)
        self.z, self.r = self.d.z, self.d.r
        self.base = Path(__file__).with_name("build") / "user"
        self.exe = (self.base / "guest.exe").read_bytes()
        self.symbols = read_symbols(self.base / "guest/guest.map")
        self.install("GUEST.EXE", self.exe)
        self.d.event(b"r")
        self.scene = self.d.event(desktop.DOWN)
        self.assertTrue(self.d.slot(1)[139:].startswith(b"GUEST.EXE\0"))
        self.audit = test_shm_app.TestShmIntegratedApps()
        self.memory = ProductionShellReplay.open("build", "konaos.bin", "konaos.map")
        self.baseline = self.audit.ledger(self.memory, self.z)

    def install(self, name, content=b"", **kwargs):
        self.z.hid.fs2_add(name, content, **kwargs)
        self.z.hid.fs2_bump_generation()

    def pid(self):
        return self.r.read(self.z, "_process_running_pid")

    def child(self, marker="entered", pid=1, app=None):
        exe, symbols = app if app else (self.exe, self.symbols)
        at = symbols["_" + marker]
        offset = int.from_bytes(exe[24:28], "little") + at - 256
        code = exe[offset:offset+8]
        self.assertEqual(len(code), 8)
        z = self.z

        def mapped(_):
            return (z.mapper.dat_bank == 1 and self.pid() == pid and
                    z.mapper.entries[8] == self.r.nucleus_bytes(
                        z, self.r.syms["_process_table"] + pid * 5, 2)[1] and
                    self.d.data(at, 8) == code)

        self.assertIsNotNone(self.r.drive(z, 3500000, {at}, mapped),
                             (marker, self.pid(), self.r.trace(z)[-120:]))

    def edit(self, tail, pause=False):
        self.assertNotEqual(sha256(self.d.event(b"a")).digest(), sha256(self.scene).digest())
        for key in tail:
            self.d.event(bytes([key]))
        if pause:
            self.d.event(F2)

    def launch(self, tail=b"", pause=False, edit=True):
        if edit:
            self.edit(tail, pause)
        self.z.hid.hid_queue.extend(ENTER)
        self.child()
        self.assertEqual(self.d.data(0x80, 3 + len(tail)), b"\x01" +
                         bytes([len(tail)]) + tail + b"\0")
        self.assertEqual(self.d.data(0x40, 12), TAG if pause else bytes(12))
        self.assertEqual(self.d.data(0x50, 12), bytes(12))

    def restored(self, same=True):
        self.d.reach("ui_wait")
        self.assertEqual(self.pid(), 0)
        self.assertEqual(self.d.data(0x50, 12), bytes(12))
        self.assertFalse(self.z.vdp.protocol_errors)
        self.audit.assert_restored(self.memory, self.z, self.baseline)
        if same:
            self.assertEqual(sha256(self.z.vdp.vram[:212*256]).digest(),
                             sha256(self.scene).digest())

    def wall(self, cycles):
        t = self.z.tstates
        self.assertIsNotNone(self.r.drive(
            self.z, 1000000, every=500, tick=lambda _: self.z.tstates-t >= cycles))

    def terminal_text(self):
        return "\n".join("".join(cell[0] for cell in row) for row in
                         v9958_screen(self.z.vdp.vram, self.z.vdp.regs[23]))

    def wait_dismissal(self):
        self.assertIsNotNone(self.r.drive(
            self.z, 1500000, every=8000,
            tick=lambda _: "SHORT OUTPUT 17" in self.terminal_text()))
        # Leave the completed final output and the empty queue to the child,
        # which completes its bounded stale-input drain before the first key.
        self.wall(1300000)
        self.assertEqual(self.pid(), 1)
        self.assertIn("SHORT OUTPUT 17", self.terminal_text())

    def test_tail_and_cancel(self):
        self.edit(b"cancel")
        self.d.event(b"\x1b")
        self.assertEqual(sha256(self.z.vdp.vram[:212*256]).digest(),
                         sha256(self.scene).digest())
        tail = b'  one "two words" "" ' + b"x" * 102
        self.assertEqual(len(tail), 123)
        self.edit(tail)
        valid = bytes(self.z.vdp.vram[:212*256])
        self.assertNotEqual(sha256(self.d.event(b"z")).digest(), sha256(valid).digest())
        self.d.event(ENTER)
        self.assertEqual(self.pid(), 0)
        self.d.event(b"\x08")
        self.d.event(tail[-1:])
        self.z.hid.hid_queue.extend(ENTER)
        self.child()
        self.assertEqual(self.d.data(0x80, 126), b"\x01\x7b" + tail + b"\0")
        self.restored()
        self.d.event(b"l")
        self.launch(edit=False)
        self.restored(same=False)

    def test_exit_and_early_close_pause(self):
        for mode in (b"", b"close"):
            with self.subTest(mode=mode):
                self.launch(mode, pause=True)
                self.wait_dismissal()
                self.assertEqual(self.d.data(0x40, 12), bytes(12))
                self.z.hid.hid_queue.extend(b". \r.")
                self.wall(350000)
                self.assertEqual(self.pid(), 1)
                self.z.hid.hid_queue.extend(b" .")
                if mode:
                    self.child("closed")
                self.restored()
                self.d.event(b"i")

    def test_child_first_key_and_nonowners(self):
        for mode in (b"first", b"absent", b"silent", b"file", b"serial", b"fail", b"failclose"):
            with self.subTest(mode=mode):
                self.launch(mode, pause=True)
                if mode in (b"fail", b"failclose"):
                    stdout = self.z.rd(0xfe)
                    self.child("con_finish")
                    self.z.wr(0xfe, stdout)
                    self.assertEqual(self.z.rd(self.symbols["_con_pause"]), 0)
                if mode == b"first":
                    self.wall(300000)
                    self.z.hid.hid_queue.extend(b"X")
                    self.child("received")
                    self.wait_dismissal()
                    self.z.hid.hid_queue.extend(b" .")
                self.restored(same=mode != b"file")
                self.scene = self.d.event(b"i")

    def test_cwd_and_mutation(self):
        self.install("TOOL", directory=True)
        self.install("TOOL/GUEST.EXE", self.exe)
        self.install("TOOL/DATA.TXT", b"Y")
        self.d.event(b"r")
        self.d.event(RIGHT)
        self.d.event(ENTER)
        self.d.event(RIGHT)
        self.scene = self.d.event(RIGHT)
        self.assertTrue(self.d.slot(1)[7:].startswith(b"/fs/TOOL\0"))
        self.assertEqual(self.d.slot(1)[2], 1)
        self.launch(b"cwd")
        self.child("relative")
        self.restored()
        self.d.event(b"p")
        self.install("Y.TXT", b"change")
        self.d.event(b"r")
        self.scene = self.d.event(desktop.DOWN)
        if self.d.slot(1)[2] != 0:
            self.scene = self.d.event(b"\x1b[D")
        self.launch(b"mutate")
        self.restored(same=False)
        self.assertEqual(self.d.slot(1)[2], 255)
        self.assertIn(b"A.TXT\0", self.d.slot(1))
        self.assertNotIn(b"GUEST.EXE\0", self.d.slot(1))

    def test_hard_semantic_failure_does_not_pause(self):
        self.launch(b"semantic", pause=True)
        self.child("before_semantic")
        state = self.symbols["_con_serial"]
        serial = self.z.rd(state)
        self.assertNotEqual(serial, 0)
        self.z.wr(state, 0xff)
        self.child("after_semantic")
        self.z.wr(state, serial)
        self.assertEqual(self.z.rd(self.symbols["_con_pause"]), 0)
        self.restored()

    def test_graphics_and_sound_clear_prior_output_eligibility(self):
        av = (self.base / "avguest.exe").read_bytes()
        symbols = read_symbols(self.base / "avguest/avguest.map")
        self.install("AV.EXE", av)
        self.z.sound_peer = SoundPeer()
        self.scene = self.d.event(b"r")
        self.launch(b"blank", pause=True)
        self.child("av_ready", pid=2, app=(av, symbols))
        self.assertEqual(self.d.data(0x40, 1), b"\x01")
        self.assertEqual(self.d.data(0x50, 12), bytes(12))
        ledger = self.audit.ledger(self.memory, self.z)
        print("graphics/audio nested", ledger[1], "free,",
              len(ledger[2]), "objects,", len(ledger[3]), "views,",
              len(ledger[-1]), "channels")
        self.assertGreaterEqual(ledger[1], 48)
        self.assertLessEqual(len(ledger[2]), 24)
        self.assertLessEqual(len(ledger[3]), 12)
        self.assertLessEqual(len(ledger[-1]), 18)
        self.assertIn(bytes([0x24])*128, self.z.vdp.vram[:256])
        self.assertEqual([(port, byte) for port, byte, _ in
                          self.z.sound_peer.writes[-3:]],
                         [(0xe0, 0x85), (0xe0, 0x20), (0xe0, 0x92)])
        self.z.hid.hid_queue.extend(b"X")
        self.child("fresh")
        self.assertEqual(self.z.rd(self.symbols["_con_pause"]), 1)
        self.restored()
        self.assertEqual([(port, byte) for port, byte, _ in
                          self.z.sound_peer.writes[-17:]], self.z.sound_peer.silence())

    def alert(self, want, at_ready=False):
        if not at_ready:
            self.restored(same=False)
        request = self.d.symbols["_job"]
        self.assertEqual(self.d.data(request, 128).split(b"\0",1)[0], want)
        self.d.check_text(112,88,want[:64].decode())
        self.assertNotEqual(sha256(self.z.vdp.vram[:212*256]).digest(),
                            sha256(self.scene).digest())
        self.d.event(b"\x1b")
        self.wall(1000000)

    def test_full_status_refusal_and_cwd_restore_error(self):
        for tail, status in ((b"fffb", b"FFFB"), (b"ffff", b"FFFF")):
            self.launch(tail)
            self.alert(b"GUEST.EXE Exit " + status)
        self.launch(b"ffff")
        self.d.reach("chdir")
        for offset, byte in enumerate(b"/fs/NOFOLDER\0"):
            self.z.wr(self.d.symbols["_job"] + 252 + offset, byte)
        self.alert(b"GUEST.EXE Exit FFFF / CWD restore failed")

        self.edit(b"fffb")
        self.z.hid.hid_queue.extend(ENTER)
        self.d.reach("chdir")
        slot = self.d.symbols["_view"] + 1955 + 7
        for offset, byte in enumerate(b"/fs/MISS\0"):
            self.z.wr(slot + offset, byte)
        self.alert(b"GUEST.EXE Refused - Cannot enter folder")

    def test_pointer_capture_ends_without_click_through(self):
        self.install("OTHER.EXE", self.exe)
        self.scene = self.d.event(b"r")
        self.edit(b"")
        self.d.event(pos=(268,98), pressed=1)
        self.d.event(b"\x1b")
        self.assertEqual(self.d.slot(1)[2], 0)
        self.edit(b"")
        self.d.event(b"\x1b")
        self.d.event(pos=(268,98), pressed=0)
        self.assertEqual(self.d.slot(1)[2], 0)
        self.d.event(pos=(268,98), pressed=1)
        self.assertEqual(self.d.slot(1)[2], 1)

    def test_invalid_pause_carrier_and_no_reloan(self):
        self.launch(pause=True)
        self.z.wr(0x4b, 1)
        self.restored()

        self.launch(b"forward", pause=True)
        self.child("uninvited", pid=2)
        self.assertEqual(self.d.data(0x40, 12), bytes(12))
        self.restored()

    def test_repeated_enter_does_not_relaunch(self):
        self.install("OTHER.EXE", self.exe)
        self.scene = self.d.event(b"r")
        self.launch(pause=True)
        self.wait_dismissal()
        self.z.hid.hid_queue.extend(b" .\r\r")
        self.restored()
        self.d.event(ENTER)
        self.assertEqual(self.pid(), 0)
        self.d.event(RIGHT)
        self.assertEqual(self.d.slot(1)[2], 1)

    def test_wrong_board_and_exhausted_pages_refuse_once(self):
        wrong = bytearray(self.exe)
        wrong[7] ^= 1
        gate = self.d.symbols["_kos_exec_gate"]
        ready = self.d.symbols["_ui_wait"]
        self.d.symbols["_exec_resume"] = gate+6

        def once(_):
            if self.z.mapper.dat_bank == 1 and self.pid() == 0:
                self.assertNotEqual(self.z.pc, gate, "reissued EXEC after refusal")
                if self.z.pc == ready:
                    return True

        owners = self.r.nucleus_address(self.r.syms["_kos_page_owner"])
        free = self.r.nucleus_address(self.r.syms["_kos_page_free"])
        for exhausted, payload, message in (
            (False, wrong, b"GUEST.EXE Refused - Wrong board"),
            (True, self.exe, b"GUEST.EXE Refused - Out of resources"),
        ):
            self.install("GUEST.EXE", payload)
            self.scene = self.d.event(b"r")
            self.z.hid.hid_queue.extend(ENTER)
            self.d.reach("kos_exec_gate")
            free_pages = [owners+i for i in range(128) if self.z.phys[owners+i] == 0]
            if exhausted:
                # Reserve otherwise free pages until the real loader refuses.
                self.assertEqual(len(free_pages), self.z.phys[free])
                for at in free_pages:
                    self.z.phys[at] = 0x80
                self.z.phys[free] = 0
            try:
                self.d.reach("exec_resume")
                self.assertTrue(self.z.f & 1)
            finally:
                if exhausted:
                    for at in free_pages:
                        self.z.phys[at] = 0
                    self.z.phys[free] = len(free_pages)
            self.assertIsNotNone(self.r.drive(self.z,2500000,{gate,ready},once))
            self.audit.assert_restored(self.memory,self.z,self.baseline)
            self.alert(message,at_ready=True)
