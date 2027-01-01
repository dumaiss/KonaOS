"""Package preview and launch through the mapped production desktop."""
import json
from pathlib import Path
import unittest

from replay import read_symbols
from tests import test_shm_app
from tests.app import test_app
from tests.test_production_shell import ProductionShellReplay
from tests.z80sim import SoundPeer
from tests.ui import desktop, launch
from tests.ui.launch import ENTER, RIGHT


def painted(data, pair, small=None):
    """Replace the independent icon planes of an otherwise identical APP."""
    out = bytearray(data)
    out[768:1024] = bytes([pair]) * 256
    out[738:768] = bytes([pair if small is None else small]) * 30
    return bytes(out)


class Packages(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.kit = test_app.AppKit
        cls.kit.setUpClass()
        cls.addClassCleanup(cls.kit.doClassCleanups)
        cls.fixture = Path(__file__).with_name("build") / "user/guest.exe"
        cls.package = cls.kit.root / "ui-guest.app"
        cls.kit.pack(cls.package, native=cls.fixture)
        cls.data = cls.package.read_bytes()

    def start(self, files, ready="desk_wait"):
        self.d = desktop.Desktop()
        self.d.start(0, files=files, ready=ready)
        self.z = self.d.z

    def test_preview_opens_only_visible_and_uses_one_record(self):
        files = {f"ROW{i:02}.APP": painted(self.data, 0x11 if i < 32 else 0x22)
                 for i in range(64)}
        self.start(files, "ui_poll")
        d, h = self.d, self.z.hid
        open_ro, read, close = h.CMD_FS2_OPEN_RO, h.CMD_FS2_READ, h.CMD_FS2_CLOSE
        first = h.fs2_counts.copy()
        # First poll sees generic names/art before any package open.
        self.assertEqual(first[open_ro], 0)
        d.check_text(184, 105, "ROW00.APP")
        self.assertNotEqual(d.area(192, 87, 32, 16), b"\x11" * 256)
        calls = []
        read_request = h._fs2_read

        def observe(seq, payload):
            token = int.from_bytes(bytes(payload[:2]), "little")
            entry, _ = h._fs2_file_for(token)
            calls.append((entry[0][0], int.from_bytes(bytes(payload[2:6]), "little"),
                          int.from_bytes(bytes(payload[6:8]), "little")))
            return read_request(seq, payload)

        h._fs2_read = observe
        previous = self.z.tstates
        for i in range(4):
            d.reach("open")
            d.reach("seek")
            self.assertEqual(d.data(self.z.sp+2, 5), bytes([0, 2, 0, 0, 0]))
            d.reach("read")
            self.assertEqual(d.data(self.z.sp+2, 2), bytes([0, 2]))
            d.reach("close")
            d.reach("ui_poll")
            self.assertEqual(h.fs2_counts[open_ro] - first[open_ro], i + 1)
            self.assertLessEqual(self.z.tstates - previous, 750_000)
            previous = self.z.tstates
        d.reach("desk_wait")
        self.assertEqual(h.fs2_counts[close] - first[close], 4)
        self.assertGreaterEqual(h.fs2_counts[read] - first[read], 4)
        self.assertEqual(set(name for name, _, _ in calls),
                         {f"ROW{i:02}.APP" for i in range(4)})
        self.assertEqual(set((offset, length) for _, offset, length in calls if offset < 1024),
                         {(512, 512)})
        print(f"four visible previews: four SDK opens/seeks/512-byte reads/closes; "
              f"provider reads {[(offset, size) for _, offset, size in calls]}")
        self.assertEqual(d.area(192, 87, 32, 16), b"\x11" * 256)

        # Start a full-view scan, then move to the end after only one preview.
        h.hid_queue.extend(b"f")
        d.reach("ui_poll")
        d.reach("ui_poll")
        self.assertEqual(d.slot(1)[5:7], bytes([6,8]))
        calls.clear()
        d.reach("ui_poll")
        self.assertEqual(calls[0][0], "ROW00.APP")
        calls.clear()
        h.mouse_reports.append((3, 0, 0, 0, 0, -20))
        d.reach("desk_wait")
        self.assertEqual(d.slot(1)[1], 16)
        self.assertEqual(set(name for name, _, _ in calls),
                         {f"ROW{i:02}.APP" for i in range(16, 64)})
        for i in range(48):
            pair = 0x11 if i < 16 else 0x22
            self.assertEqual(d.area(16 + 60*(i % 8), 24 + 27*(i // 8), 32, 16),
                             bytes([pair]) * 256)
        self.assertFalse(any(h.fs2_slots))
        self.assertFalse(self.z.vdp.protocol_errors)

    def test_plane_fallback_and_replacement(self):
        valid = painted(self.data, 0x11, 0x44)
        short = self.data[:1000]
        malformed = self.data[:516] + b"\x02" + self.data[517:]
        self.start({"A.APP": valid, "B.APP": short, "C.APP": malformed,
                    "D.APP": painted(self.data, 0x11)})
        d, h = self.d, self.z.hid
        self.assertEqual(d.area(192, 87, 32, 16), b"\x11"*256)
        self.assertNotEqual(d.area(252, 87, 32, 16), b"\x11"*256)
        self.assertNotEqual(d.area(192, 114, 32, 16), b"\x11"*256)
        d.event(b"l")
        self.assertNotEqual(d.area(182, 87, 10, 6), b"\x44"*30)
        self.assertEqual(d.area(182, 114, 10, 6), b"\x11"*30)
        d.event(desktop.DOWN)
        for _ in range(3):
            d.event(desktop.DOWN)
        self.assertEqual(d.area(182, 114, 10, 6), b"\x22"*30)
        h.fs2_add("D.APP", painted(self.data, 0x22))
        h.fs2_bump_generation()
        d.event(b"r")
        self.assertEqual(d.slot(1)[2], 3)
        self.assertEqual(d.area(182, 114, 10, 6), b"\x11"*30)
        self.assertFalse(any(h.fs2_slots))

    def test_app_launch_arguments_pause_and_invalid_icon(self):
        # A non-palette icon must still launch the packaged executable.
        valid = painted(self.data, 0x44)
        runner = launch.Launch()
        runner.setUp()
        runner.z.hid.fs2_files.pop(("GUEST.EXE",))
        runner.install("RUN.APP", valid)
        runner.d.event(b"r")
        runner.scene = runner.d.event(desktop.DOWN)
        runner.baseline = runner.audit.ledger(runner.memory, runner.z)

        runner.launch(b' "one two" ', pause=True)
        runner.wait_dismissal()
        runner.z.hid.hid_queue.extend(b" .")
        runner.restored()
        runner.d.event(b"l")
        runner.scene = runner.d.event(RIGHT)
        runner.launch(b"ffff")
        runner.alert(b"RUN.APP Exit FFFF")

    def test_valid_preview_does_not_authorize_bad_catalog_or_native(self):
        keys = test_app.catalog(self.data)
        bad_container = test_app.set_u32(self.data, keys[b"EXEC.Z80"] + 48, 1)
        at = 512 * test_app.le(self.data, keys[b"EXEC.Z80"] + 48)
        wrong_board = bytearray(self.data)
        wrong_board[at+7] ^= 1
        self.start({"A.APP": painted(bad_container, 0x11),
                    "B.APP": painted(wrong_board, 0x22)})
        d, h = self.d, self.z.hid
        self.assertEqual(d.area(192, 87, 32, 16), b"\x11"*256)
        runner = launch.Launch()
        runner.d, runner.z, runner.r = d, self.z, d.r
        for message in (b"A.APP Refused - Invalid APP", b"B.APP Refused - Wrong board"):
            runner.scene = d.event(RIGHT)
            d.event(ENTER)
            runner.alert(message, at_ready=True)
            self.assertFalse(any(h.fs2_slots))

    def test_media_failure_ends_the_pass_and_refreshes(self):
        self.start({"A.APP": painted(self.data, 0x11),
                    "B.APP": painted(self.data, 0x22)}, "ui_poll")
        d, h = self.d, self.z.hid
        h.fs2_read_fault = "stale"
        reads = h.fs2_counts[h.CMD_FS2_READ]
        d.reach("desk_wait")
        self.assertEqual(h.fs2_counts[h.CMD_FS2_READ] - reads, 1)
        self.assertEqual(d.slot(1)[2], 255)
        self.assertNotEqual(d.area(192, 87, 32, 16), b"\x11"*256)
        self.assertNotEqual(d.area(252, 87, 32, 16), b"\x22"*256)
        h.fs2_read_fault = None
        d.event(b"r")
        self.assertEqual(d.area(192, 87, 32, 16), b"\x11"*256)
        self.assertEqual(d.area(252, 87, 32, 16), b"\x22"*256)
        h.fs2_add("A.APP", painted(self.data, 0x55))
        h.fs2_bump_generation()
        d.event(b"r")
        self.assertNotEqual(d.area(192, 87, 32, 16), b"\x11"*256)
        self.assertFalse(any(h.fs2_slots))

    def test_app_verifier_stack_with_mapped_nmi(self):
        self.start({"A.APP": painted(self.data, 0x11)})
        d, z, r = self.d, self.z, self.d.r
        report = json.loads((desktop.USER / "kview/kview.report.json").read_text())
        package, = (seg for seg in report["segments"] if seg["name"] == "package")
        verifier = d.symbols["_kres_open_verified"]
        self.assertGreaterEqual(verifier, package["link_base"])
        offset = package["payload_offset"] + verifier - package["link_base"]
        code = d.exe[offset:offset+8]
        root_page = z.mapper.entries[8]

        def in_verifier(_):
            if (z.mapper.dat_bank == 1 and z.mapper.entries[8] == root_page
                    and d.data(verifier, 8) == code):
                return True

        low, top = report["stack"]["base"], report["stack"]["top"]
        d.event(RIGHT)
        boundary = z.sp
        canary = bytes((i*45+37)&255 for i in range(boundary-low))
        for i, value in enumerate(canary):
            z.wr(low+i,value)
        free = r.read(z, "_kos_page_free")
        z.hid.hid_queue.extend(ENTER)
        self.assertIsNotNone(r.drive(z, 3_500_000, {verifier}, in_verifier))
        z.nmi_pending = True
        d.reach("desk_wait")
        self.assertEqual(r.read(z, "_kos_page_free"), free)
        self.assertFalse(any(z.hid.fs2_slots))
        changed = [i for i, value in enumerate(canary) if z.rd(low+i) != value]
        self.assertTrue(changed)
        self.assertGreaterEqual(min(changed), 32)
        print(f"KView APP verifier and return with NMI: {top-low-min(changed)}/{top-low}; "
              f"{min(changed)} bytes spare, {free} free pages restored.")

    def test_same_package_plays_and_updates_both_kview_lists(self):
        self.start({"MOVED.APP": self.kit.game})
        d, z = self.d, self.z
        z.sound_peer = SoundPeer()
        runner = launch.Launch()
        runner.d, runner.z, runner.r = d, z, d.r
        runner.audit = test_shm_app.TestShmIntegratedApps()
        runner.memory = ProductionShellReplay.open(desktop.OLD, "konaos.bin", "konaos.map")
        native = (self.kit.example / "build/user/signal.exe").read_bytes()
        symbols = read_symbols(self.kit.example / "build/user/signal/signal.map")

        def playable():
            z.step()
            runner.child("keyboard_getc", app=(native, symbols))

        d.event(b"\t")
        d.event(b"w")
        d.event(b"n")
        self.assertEqual([d.slot(i)[4] for i in range(2)], [1, 1])
        d.event(RIGHT)
        runner.baseline = runner.audit.ledger(runner.memory, z)
        z.hid.hid_queue.extend(ENTER)
        playable()
        self.assertEqual(z.vdp.vram[66*256 + 72], 0xff)
        self.assertGreaterEqual(d.r.read(z, "_kos_page_free"), 78)
        self.assertFalse(any(z.hid.fs2_slots))

        # This route collects both beacons and reaches the exit in the SDK maze.
        steps = b"ssssddddddddwwdssss"
        start = z.tstates
        for key in steps:
            z.hid.hid_queue.append(key)
            playable()
        self.assertEqual(z.vdp.vram[138*256 + 180], 0xff)
        while z.tstates-start < 15_000_000:
            playable()
        notes = {(value & 0x0f) for port,value,_ in z.sound_peer.writes
                 if port == 0xe0 and value & 0xf0 == 0x80}
        self.assertGreaterEqual(len(notes), 2)
        z.hid.hid_queue.extend(b"p")
        playable()
        self.assertEqual(bytes(z.hid.fs2_files[("SIGNAL.SAV",)]), len(steps).to_bytes(2,"little"))
        self.assertEqual(bytes(z.hid.fs2_files[("MOVED.APP",)]), self.kit.game)
        z.hid.hid_queue.extend(b"q")
        runner.restored(same=False)
        for i in range(2):
            self.assertEqual(d.slot(i)[4], 2)
            self.assertIn(b"SIGNAL.SAV\0", d.slot(i))
        self.assertEqual(d.slot(0)[2], 0)

    def test_rear_occlusion_and_exposure(self):
        art = painted(self.data, 0x11)
        self.start({"A.APP": art, "B.APP": art, "C.APP": art, "D.APP": art,
                    "Z/NEW.APP": painted(self.data, 0x22)})
        d, h = self.d, self.z.hid
        for _ in range(5):
            d.event(RIGHT)
        d.event(b"\t")
        d.event(b"w")
        d.event(pos=(300,100), wheel=1)
        self.assertEqual(d.slot(1)[1:3], bytes([0,4]))

        opens = []
        original = h._fs2_open

        def observe(seq, payload, writable):
            if not writable:
                opens.append(h._fs2_lookup(h._fs2_unpack(bytes(payload[:11]))))
            return original(seq,payload,writable)

        h._fs2_open = observe
        d.event(b"n")
        d.event(b"i")
        self.assertTrue(d.slot(0)[7:].startswith(b"/fs/Z\0"))
        self.assertEqual(d.area(80, 51, 32, 16), b"\x22"*256)
        self.assertEqual(d.area(252, 87, 32, 16), b"\x11"*256)
        self.assertNotEqual(d.area(192, 87, 32, 16), b"\x11"*256)
        self.assertNotIn(("A.APP",), opens)

        opens.clear()
        d.event(pos=(132, 43), pressed=1, buttons=1, ready="ui_poll")
        d.event(pos=(88, 43), buttons=1, ready="ui_poll")
        d.event(pos=(88, 43))
        self.assertEqual(d.area(192, 87, 32, 16), b"\x11"*256)
        self.assertEqual(d.area(36, 51, 32, 16), b"\x22"*256)
        self.assertIn(("A.APP",), opens)
