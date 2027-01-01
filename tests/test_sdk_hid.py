"""Build independent clients from make sdk, then replay on the production image."""

import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tarfile
import tempfile
import unittest

from tests.test_production_shell import CARD_PROMPT, ProductionShellReplay
from tests.test_sdk_package import _sdk_version
from tests.test_sdk import _symbols, _linked_modules
from tests import test_shm_app
from z80sim import SoundPeer, read_symbols
from replay import process_here, shell_process

ROOT = Path(__file__).resolve().parents[1]


class StandaloneInput(unittest.TestCase):
    def launch(self, name):
        tmp = tempfile.TemporaryDirectory(prefix="hid-client-")
        self.addCleanup(tmp.cleanup)
        tar = ROOT / "build/sys" / ("kos-sdk-%s.tar.gz" % _sdk_version())
        with tarfile.open(tar) as archive:
            archive.extractall(tmp.name, filter="data")
        sdk, = Path(tmp.name).iterdir()
        work = sdk / "hid"
        shutil.copytree(ROOT / "tests/hid/sdk", work)
        proc = subprocess.run(["make", "-j1", name], cwd=work, text=True,
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                              env={"PATH": os.environ["PATH"], "HOME": tmp.name})
        self.assertEqual(proc.returncode, 0, proc.stdout)
        self.assertNotIn(str(ROOT), proc.stdout)
        out = work / "build/user"
        exe = (out / (name + ".exe")).read_bytes()
        link = out / name / (name + ".map")
        report = json.loads(link.with_suffix(".report.json").read_text())
        self.assertEqual(report["sha256"], hashlib.sha256(exe).hexdigest())
        self.assertEqual(report["stack"]["size"], 512)
        modules = _linked_modules(_symbols(str(link)))
        print(name, "EXE", len(exe), report["sha256"], "map",
              hashlib.sha256(link.read_bytes()).hexdigest(), "image/BSS",
              report["image"]["size"], report["bss"]["size"], sorted(modules))
        if name == "rawhid":
            self.assertTrue({"keyboard", "mouse", "ipc"} <= modules)
            self.assertFalse({"pointer", "console_proto", "console_io", "key",
                              "shm", "xmem", "gfx", "tui_mouse"} & modules)
            self.assertNotIn(b"/dev/video", exe)
        self.sym = read_symbols(link)
        r = self.r = ProductionShellReplay.open("build", "konaos.bin", "konaos.map")
        z = self.z = r.make_cpu(True, {"TEST.EXE": exe})
        z.sound_peer = SoundPeer()
        r.run_to(z, CARD_PROMPT)
        r.idle(z)
        self.since = len(z.glyphs)
        self.base = self.ledger()
        self.parent = tuple(z.mapper.entries[8:])
        self.parent_pid = shell_process(r, z)
        self.std = self.data(0xFE, 2)
        self.at = self.sym["_marker"]
        offset = report["header"]["primary_payload_offset"] + self.at - 0x100
        self.code = exe[offset:offset + 8]
        self.assertEqual(len(self.code), 8)
        z.hid.hid_queue.extend(b"/fs/test.exe\r")
        self.assertIsNotNone(r.drive(z, 80000000, watch={self.at},
                                     hook=lambda _: True if self.here() else None))
        self.pages = tuple(z.mapper.entries[8:])
        self.child_pid = process_here(r, z)
        self.assertIsNotNone(self.child_pid)
        self.assertNotEqual(self.child_pid, self.parent_pid)
        # The same tag is safe only with independent rows and a suspended lender.
        live = self.ledger()[-1]
        child_std = self.data(0xFE, 2)
        self.assertEqual(len(set(child_std)), 2)
        for old, new in zip(self.std, child_std):
            lender = (self.parent_pid, old & 31)
            borrower = (self.child_pid, new & 31)
            source = self.base[-1][lender]
            self.assertEqual(source[:2], bytes((old, self.parent_pid)))
            self.assertEqual(live[lender], bytes((old, 64 + self.child_pid)) + source[2:])
            self.assertEqual(live[borrower], bytes((new, self.child_pid)) + source[2:])
        print(name, "parent / child map", self.parent, self.pages,
              "standard channels", list(self.std), list(self.data(0xFE, 2)))

    def here(self):
        z = self.z
        return (z.pc == self.at and z.mapper.dat_bank == 1
                and z.mapper.entries[8] != self.parent[0]
                and self.data(self.at, 8) == self.code)

    def data(self, start, size):
        return bytes(self.z.rd(start + i) for i in range(size))

    def ledger(self):
        return test_shm_app.TestShmIntegratedApps().ledger(self.r, self.z)

    def results(self, at, values):
        self.assertEqual(struct.unpack("<%dh" % len(values),
                         self.data(self.sym["_results"] + 2 * at, 2 * len(values))), values)

    def advance(self, label, keys=b"", serial=b"", mice=(), requests=0, count=0):
        z, peer = self.z, self.z.hid
        peer.hid_queue.extend(keys)
        z.sio_rx.extend(serial)
        peer.mouse_reports.extend(mice)
        n, c, d = len(peer.hid_requests), peer.mouse_commands, peer.hid_delivered
        start = z.tstates
        low = z.sp
        for step in range(1000000):
            if step and self.here():
                break
            if z.mapper.dat_bank == 1 and z.mapper.entries[8] == self.pages[0]:
                low = min(low, z.sp)
            self.r.feed(z)
            z.step()
        else:
            self.fail(("marker timeout", label, self.r.trace(z)[-160:]))
        self.assertEqual(tuple(z.mapper.entries[8:]), self.pages)
        self.assertEqual(peer.hid_requests[n:], [16] * requests)
        self.assertEqual(peer.hid_delivered - d, count)
        self.assertEqual(peer.mouse_commands - c, len(mice))
        self.assertFalse(peer.mouse_reports)
        self.assertLessEqual(0xE000 - low + 10, 512)
        print(label, "T", z.tstates - start, "app stack", 0xE000 - low, "fetch",
              peer.hid_requests[n:], "bytes", count, "mouse", len(mice),
              "channels", len(self.ledger()[-1]))

    def separate_video(self, ledger):
        # The parent yields its exclusive drawing handle before EXEC.
        # The reacquired handle can have a different tag and slot.
        rows = ledger[-1].copy()
        index, = (i for i, row in rows.items() if row[2] & 0x80)
        video = rows.pop(index)
        self.assertEqual((self.parent_pid, video[0] & 31), index)
        return ledger[:-1], rows, video[1:]

    def assert_child_channels(self, extra):
        _, parent, _ = self.separate_video(self.base)
        live = self.ledger()[-1]
        # The two live standard tags are inaccessible to the parent
        # during its foreground loan. Endpoint and object stay unchanged.
        for index, row in parent.items():
            expected = row[:1] + bytes([64 + self.child_pid]) + row[2:] if row[0] in self.std else row
            self.assertEqual(live[index], expected)
        children = [v for i, v in live.items() if i not in parent]
        self.assertEqual(len(children), extra)
        self.assertTrue(all(row[1] == self.child_pid for row in children))

    def finish(self):
        self.r.run_to(self.z, CARD_PROMPT, since=self.since)
        self.r.idle(self.z)
        self.assertEqual(tuple(self.z.mapper.entries[8:]), self.parent)
        self.assertEqual(self.data(0xFE, 2), self.std)
        self.assertEqual(self.separate_video(self.ledger()),
                         self.separate_video(self.base))
        return self.r.trace(self.z, self.since)

    def test_explicit_devices(self):
        self.launch("rawhid")
        self.assert_child_channels(4)
        self.advance("empty")
        self.results(2, (0, -9, 0))
        burst = bytes([0, 255] + list(range(2, 20)))
        self.advance("refusals", burst)
        self.results(5, (-2, -2, -2, 0, -2, -2, -2))
        self.assertEqual(bytes(self.z.hid.hid_queue), burst)
        self.advance("poll twice", requests=1, count=16)
        self.results(12, (1, 1))
        self.assertEqual(bytes(self.z.hid.hid_queue), burst[16:])
        self.advance("drain", requests=1, count=4)
        self.results(14, (0, 255, 18, 0))
        self.assertEqual(self.data(self.sym["_burst"] + 2, 18), burst[2:])
        self.z.hid.hid_faults.append("short")
        report = (3, 1, 2, -18, 30, -2)
        self.advance("damaged reply and penalty", b"K", mice=[report], requests=1)
        self.results(18, (-9, 0, 0, 0, 0, 0))
        self.assertEqual(self.data(self.sym["_report"], 9), struct.pack("<BBBhhh", *report))
        self.advance("recovered", mice=[report, (3, 0, 0, 0, 0, 1)], requests=1, count=1)
        self.results(24, (75, 1, 1))
        self.assertEqual(struct.unpack("<hhhhhhBBB", self.data(self.sym["_tracker"], 15))[1:],
                         (32, 80, 100, 100, -1, 0, 2, 1))
        self.advance("close")
        self.results(27, (0, 0, -2, -2))
        self.assert_child_channels(2)
        self.finish()

    def test_standard_decoder_and_serial_rescue(self):
        self.launch("hkeys")
        self.advance("CSI", b"\x1b[", requests=1, count=2)
        self.advance("stage and SS3", b"A\x1bO", requests=1, count=3)
        self.advance("function and bare ESC", b"P\x1b", requests=1, count=2)
        self.advance("reject and replay", b"\x1bOZ", requests=1, count=3)
        self.advance("SS3 home and end", b"\x1bOH\x1bOF", requests=1, count=6)
        self.results(14, (0x110, 0x111))
        self.advance("rescue", b"K", b"\x1b\x1b\x1bS", requests=1, count=1)
        self.results(0, (0, 1, 1, 0x101, 0, 0x121, 27, 1, 27, 79, 90, 83, 75, 0))
        self.finish()
        self.assertIn(CARD_PROMPT.encode(), bytes(self.z.sio_tx))

    def test_exit_preserves_status_and_flush_order(self):
        self.launch("hflush")
        self.assertIn("first-", self.r.trace(self.z, self.since))
        trace = self.finish()
        self.assertIn("first-second", trace)
        self.assertIn("[exit 73]", trace)
