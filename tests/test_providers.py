"""Exercise live BIND, EXEC and device rows in the mapped production image."""
import hashlib
import json
import re
import subprocess
import unittest
from pathlib import Path

from tests.test_production_shell import CARD_PROMPT, ProductionShellReplay
from tests.test_sdk import _linked_modules, _symbols
from tests.test_sdk_package import _sdk_version
from tests import test_shm_app
from perf_os_sdk import stack_regions
from z80sim import SoundPeer, read_symbols

ROOT = Path(__file__).resolve().parents[1]


class Providers(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        work = ROOT / "tests/providers"
        sdk = ROOT / "build/sys" / ("kos-sdk-" + _sdk_version())
        subprocess.run(["make", "-B", "-j1", "custody", "KOS_SDK_ROOT=" + str(sdk)],
                       cwd=work, check=True)
        out = work / "build/user"
        cls.exe = (out / "custody.exe").read_bytes()
        link = out / "custody/custody.map"
        report = json.loads(link.with_suffix(".report.json").read_text())
        assert report["sha256"] == hashlib.sha256(cls.exe).hexdigest()
        cls.symbols = read_symbols(link)
        cls.modules = _linked_modules(_symbols(str(link)))
        print("custody", report["sha256"], "bytes", len(cls.exe), sorted(cls.modules))
        cls.r = ProductionShellReplay.open("build", "konaos.bin", "konaos.map")
        cls.audit = test_shm_app.TestShmIntegratedApps()
        cls.regions = stack_regions(cls.r.syms)

    def data(self, addr, size):
        return bytes(self.z.rd(addr + i) for i in range(size))

    def ledger(self):
        return self.audit.ledger(self.r, self.z)

    def marker(self, label):
        at = self.symbols["_" + label]
        off = int.from_bytes(self.exe[24:28], "little") + at - 256
        return at, self.exe[off:off + 8]

    def reach(self, label, depth=0, measure=False):
        z, r = self.z, self.r
        at, code = self.marker(label)
        bad, trap = self.marker("failed")

        def match(_):
            if not z.mapper.dat_bank or z.mapper.entries[8] == self.shell:
                return
            if z.pc == bad and self.data(bad, 8) == trap:
                self.fail((self.mode, label, "C check failed", z.rd16(self.symbols["_failure"])))
            if z.pc == at and self.data(at, 8) == code:
                page = z.mapper.entries[8]
                if depth == len(self.pages):
                    self.assertNotIn(page, self.pages)
                    self.pages.append(page)
                self.assertEqual(self.pages[depth], page)
                return True

        z.step()
        if not measure:
            self.assertIsNotNone(r.drive(z, 50000000, watch={at, bad}, hook=match),
                                 (self.mode, label, r.trace(z)[-80:]))
            return
        lows = {}
        start = z.tstates
        for _ in range(2500000):
            if z.pc in (at, bad) and match(0):
                break
            if z.mapper.dat_bank and 0xd000 <= z.sp <= 0xe000:
                lows["app"] = max(lows.get("app", 0), 0xe000 - z.sp)
            for name, bottom, top in self.regions:
                if bottom < z.sp <= top:
                    lows[name] = max(lows.get(name, 0), top - z.sp)
            z.step()
        else:
            self.fail(("timeout", self.mode, label))
        print(self.mode, label, "T", z.tstates - start, "observed bytes", lows)
        self.assertLessEqual(lows.get("app", 0) + 10, 512)
        for name, bottom, top in self.regions:
            self.assertLessEqual(lows.get(name, 0) + 8, top - bottom)

    def boot(self, serial, files):
        self.serial = serial
        self.r = r = ProductionShellReplay.open(
            "build-console-serial-selftest" if serial else "build",
            "konaos-console-serial-selftest.bin" if serial else "konaos.bin", "konaos.map")
        self.regions = stack_regions(r.syms)
        z = self.z = r.make_cpu(True, files)
        z.sound_peer = SoundPeer()
        if serial:
            z.sio_rx.extend(b"\xaa\x55")
        self.queue = z.sio_rx if serial else z.hid.hid_queue
        self.since = 0
        self.prompt()
        self.shell = z.mapper.entries[8]
        self.home = tuple(z.mapper.entries[8:])
        self.base = self.ledger()
        return z

    def prompt(self):
        z, r = self.z, self.r
        if self.serial:
            self.assertIsNotNone(r.drive(z, 100000000, tick=lambda _:
                bytes(z.sio_tx[self.since:]).endswith(CARD_PROMPT.encode())), bytes(z.sio_tx[-160:]))
        else:
            r.run_to(z, CARD_PROMPT, since=self.since)
        r.idle(z)
        self.since = len(z.sio_tx) if self.serial else len(z.glyphs)

    def restored(self, renewed=False):
        self.assertEqual(tuple(self.z.mapper.entries[8:]), self.home)
        own, free, rows, views, names, channels = self.base
        if renewed:
            rows = {k: bytearray(v) for k, v in rows.items()}
            names = bytearray(names)
            names[9] += 1
            names[11] += 1
            for v in rows.values():
                v[2] += 1
                v[24] += 1
        live = self.ledger()
        self.assertEqual(live[:5], (own, free, rows, views, names))
        for table in (channels, live[5]):
            for slot, row in table.items():
                self.assertEqual(row[0] & 31, slot[1])
        self.assertEqual(sorted(row[1:] for row in channels.values()),
                         sorted(row[1:] for row in live[5].values()))

    def start(self, mode):
        self.mode = mode
        self.pages = []
        z = self.boot(mode in "abupowleqz", {"CUSTODY.EXE": self.exe})
        r = self.r
        self.irq = r.nucleus(r.syms["_irq_registry_handlers"]) + 2 * 6
        self.events = 255 * 8192 + (r.syms["_kos_event_table"] & 8191)
        self.assertEqual(self.data(0x40, 12) + self.data(0x50, 12), bytes(24))
        parent = z.rd(254)
        self.queue.extend(("/fs/custody.exe " + mode + "\r").encode())
        self.reach("inject")
        z.wr(self.symbols["_foreign"], parent)
        keys, video, serial, file = self.data(self.symbols["_devices"], 4)
        self.assertGreaterEqual(min(keys, video, serial, file), 32)
        self.out = z.rd(254)
        pid = r.nucleus_bytes(z, r.syms["_process_running_pid"], 1)[0]
        chan = r.process_address(z, pid, 156)
        # Equal parent and child tags resolve in the child. The standard
        # type query exercises the equal number. Keep an absent local control.
        rows = r.live_channels(z)
        if rows.get((pid, parent & 31), b"")[:1] == bytes([parent]):
            self.assertEqual(rows[pid, parent & 31][1], pid)
            z.wr(self.symbols["_foreign"], 47)
            self.assertNotIn((pid, 15), rows)
        self.video_tag = video
        self.ep = z.phys[chan + 4 * (video & 31) + 2]
        if mode == "r":
            # Isolated mixed-row control *after* real shell and child startup.
            # There is no user remap syscall. Preserve both real tags and
            # ownership. Change just the standard row's endpoint and object.
            target, source = (chan + 4 * (h & 31) for h in (self.out, serial))
            self.assertEqual(z.phys[target + 1], z.phys[source + 1])
            refs = r.nucleus_bytes(z, r.syms["_ipc_refs_page"], 1)[0] * 8192
            for at, delta in ((target, -1), (source, 1)):
                ep, obj = z.phys[at+2:at+4]
                word = refs + 512*ep + 2*obj
                old = int.from_bytes(z.phys[word:word+2], 'little')
                self.assertTrue(0 < old < 512)
                z.phys[word:word+2] = (old + delta).to_bytes(2, 'little')
            z.phys[target + 2:target + 4] = z.phys[source + 2:source + 4]
        saved = self.ledger()
        rx, tx, pixels = len(z.hid.hid_requests), len(z.sio_tx), bytes(z.vdp.vram)
        self.reach("queried", measure=mode == "i")
        self.assertEqual((len(z.hid.hid_requests), len(z.sio_tx)), (rx, tx))
        self.assertEqual(bytes(z.vdp.vram), pixels)
        self.assertEqual(saved, self.ledger())

    def resources(self):
        z = self.z
        self.assertFalse(any(z.phys[self.irq:self.irq + 2]))
        self.assertFalse(any(z.phys[i] for i in range(self.events, self.events + 24, 6)))
        self.assertEqual(z.vdp.regs[15], 2)
        self.assertFalse(z.vdp.regs[1] & 32)
        self.assertFalse(z.vdp.protocol_errors)

    def finish(self):
        z, r = self.z, self.r
        r.pump(z)
        self.prompt()
        self.restored()
        if self.serial:
            self.resources()
        else:
            self.assertTrue(any(z.phys[self.irq:self.irq + 2]))
            self.assertFalse(z.vdp.protocol_errors)
        print(self.mode, "restored prompt and ledger, frame IRQs", z.vdp.frame_irqs)

    def test_routes_and_retirement(self):
        self.start("r")
        self.reach("child_ready", 1)
        self.reach("reused")
        self.assertFalse(self.z.rd(254))
        self.assertEqual(self.ledger()[-1][1, self.out & 31][0], self.out)
        self.reach("child_ready", 1)
        self.assertFalse(self.z.rd(254))
        self.reach("done")
        self.finish()

    def test_rescue_under_hold(self):
        self.start("s")
        z = self.z
        self.reach("held")
        sent = bytes(z.sio_tx)
        z.sio_rx.extend(b"Q")
        self.reach("held_done")
        self.assertEqual(bytes(z.sio_rx), b"Q")
        self.assertEqual(bytes(z.sio_tx), sent)
        p = self.r.driver_physical(z, self.r.syms["_sio0b_state"])
        self.assertEqual(bytes(z.phys[p:p + 3]), b"\x01\x00\x01")
        self.reach("done")
        self.assertFalse(z.sio_rx)
        self.finish()

    def test_invitation_and_guard(self):
        self.assertFalse(self.modules & {"console_io", "console_proto", "shm", "gfx"})
        self.start("i")
        z = self.z
        self.reach("before_yield")
        z.vdp.vram[0] = 0x9b
        original = bytes(z.vdp.vram)
        self.assertTrue(any(z.phys[self.irq:self.irq + 2]))
        self.reach("gap", measure=True)
        self.resources()
        self.assertEqual(bytes(z.vdp.vram), original)
        self.reach("child_ready", 1)
        self.assertEqual(self.data(128, 126), bytes([1, 123]) + b"c" + b"x" * 122 + b"\0")
        invitation = self.data(64, 12)
        self.assertEqual(invitation[2], self.pages[0])
        self.assertEqual(invitation[4:8], b"\xae\xb6\x34\x12")
        for a in (0x20, 0x28, 0x30, 0x66):
            self.assertEqual(z.rd(a), 0xc3)
        self.assertTrue(z.rd(254) and z.rd(255))
        z.wr(self.symbols["_foreign"], self.video_tag)
        self.reach("child_ready", 2)
        self.assertEqual(self.data(64, 12), invitation[:6] + b"\x35" + invitation[7:])
        z.wr(self.symbols["_foreign"], self.video_tag)
        self.reach("nested_return", 1)
        self.reach("returned")
        self.assertEqual(bytes(z.vdp.vram), original)
        self.resources()
        self.assertEqual(len([v for v in self.ledger()[-1].values()
                              if v[2:] == bytes((self.ep, 1))]), 2)
        self.reach("done", measure=True)
        self.assertEqual(bytes(z.vdp.vram), original)
        self.finish()

    def test_release_orders_and_events(self):
        for mode in "abupow":
            with self.subTest(mode=mode):
                self.start(mode)
                z = self.z
                self.reach("drawing")
                z.vdp.frame_period = 166667
                self.reach("frame_live")
                self.assertTrue(z.vdp.regs[1] & 32)
                self.assertEqual(z.vdp.regs[15], 0)
                self.assertGreater(z.vdp.frame_irqs, 0)
                calls = []
                shim = self.r.syms["_v9958_driver_dispatch_shim"]

                def released(_):
                    if self.r.driver_here(z, shim) and z.bc >> 8 == 255:
                        self.assertEqual(z.a, 128)
                        calls.append((z.bc & 255, z.de))
                        if len(calls) == 3:
                            return True

                index = len(z.vdp.reg_writes)
                if mode in "ab":
                    self.assertIsNotNone(self.r.drive(z, 3000000, watch={shim & 65535},
                                                      hook=released))
                    expected = [(1, 0), (2, 1)]
                    self.assertEqual(calls, [(0,0)] + (expected if mode == "a" else expected[::-1]))
                else:
                    self.reach("done", measure=mode == "u")
                self.finish()
                if mode == "w":
                    self.assertEqual(z.vdp.reg_writes[index][:2], (0, 15))
                    index += 1
                self.assertEqual(z.vdp.reg_writes[index][:2], (0, 1))
                print("teardown", mode, calls, z.vdp.reg_writes[index][:2])

    def test_last_guard_and_full_table(self):
        self.start("l")
        self.reach("drawing")
        self.z.vdp.vram[0] = 0x9b
        self.reach("abandoned")
        self.resources()
        self.assertEqual(self.z.vdp.vram[0], 0x9b)
        self.finish()
        self.assertNotEqual(self.z.vdp.vram[0], 0x9b)
        self.start("t")
        self.reach("full")
        self.assertEqual(sum(pid == 1 for pid, _ in self.ledger()[-1]), 16)
        self.finish()

    def test_quarantine_and_exhaustion(self):
        for mode in "qez":
            with self.subTest(mode=mode):
                self.start(mode)
                self.reach("drawing")
                z = self.z
                if mode == "q":
                    self.assertTrue(any(z.phys[self.irq:self.irq + 2]))
                    z.phys[self.irq:self.irq + 2] = bytes(2)
                else:
                    listing = (ROOT / "build-console-serial-selftest/drv_v9958_driver.lst").read_text()
                    offset = int(re.search(r"(?m)^\s*([\dA-F]{8})\s+\d+ _video_epoch:", listing)[1], 16)
                    base = self.r.checked_link["areas"]["drv_v9958_driver:_DRIVER_STATE"][0]
                    slot = self.r.driver_physical(z, base + offset)
                    z.phys[slot:slot + 2] = b"\xff\x7f"
                self.reach("quarantined")
                self.resources()
                self.assertFalse(any(row[2] & 128 for row in self.ledger()[-1].values()))
                self.finish()
                print("denied after", mode, "no drawing row, claim or events")
