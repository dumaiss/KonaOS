"""Combined foreground tests. Use actual production and serial shell images."""
import hashlib
import json
import re
import subprocess
import unittest
from pathlib import Path

from tests import test_providers as providers
from tests.test_tui_sim import parse_serial_screen
from replay import v9958_screen
from z80sim import read_symbols

ROOT = Path(__file__).resolve().parents[1]
WORK = ROOT / "tests/presentation"
OUT = WORK / "build/user"


class Presentation(unittest.TestCase):
    boot = providers.Providers.boot
    prompt = providers.Providers.prompt
    marker = providers.Providers.marker
    data = providers.Providers.data
    ledger = providers.Providers.ledger
    restored = providers.Providers.restored
    reach = providers.Providers.reach

    @classmethod
    def setUpClass(cls):
        subprocess.run(["make", "-B", "-j1", "session", "input", "bank", "checks"],
                       cwd=WORK, check=True)
        cls.audit = providers.test_shm_app.TestShmIntegratedApps()
        cls.apps = {}
        for name in ("checks", "session", "input", "bank"):
            exe = (OUT / (name+".exe")).read_bytes()
            link = OUT / name / (name+".map")
            report = json.loads(link.with_suffix(".report.json").read_text())
            assert report["sha256"] == hashlib.sha256(exe).hexdigest()
            assert report["header"]["abi_version"] == 6
            cls.apps[name] = exe, read_symbols(link)
            print(name, report["sha256"], "map", hashlib.sha256(link.read_bytes()).hexdigest())
        symbols = cls.apps["input"][1]
        assert "_key_poll" in symbols and "_gfx_open" in symbols
        assert not set(symbols).intersection(("_con_start", "_term_write", "_screen_text", "_xopen"))

    def start(self, mode, serial=False, name="checks", monitor=False):
        self.mode, self.pages = mode, []
        self.exe, self.symbols = self.apps[name]
        cmd = "/fs/" + name + ".exe " + mode
        z = self.boot(serial, {name.upper()+".EXE": self.exe, "IN.BIN": b"A\x00Z"})
        if mode in ("H", "J"):
            cmd = name + " " + mode
        if monitor:
            self.queue.extend(b"monitor\r")
            self.r.run_to(z, "Z80> ", since=self.since)
            self.since = len(z.glyphs)
            cmd = "x " + cmd
        self.queue.extend((cmd+"\r").encode())
        self.reach("entry")
        # The first publication holds the carrier page directly after its key.
        page = self.ledger()[4][8]
        self.assertGreaterEqual(page, 128)
        self.page = page * 8192
        self.assertEqual(z.phys[self.page], 0x51)
        self.assertEqual(self.data(0x40, 12), bytes(z.phys[self.page+1:self.page+13]))
        self.before = bytes(z.vdp.vram)
        self.tx = len(z.sio_tx)
        return z

    def finish(self, renew=False):
        z = self.z
        self.r.pump(z)
        self.prompt()
        self.restored(renew)
        self.assertFalse(z.vdp.protocol_errors)
        print(self.mode, self.pages, "renewed" if renew else "preserved", "free", self.ledger()[1])

    def screen(self):
        if self.serial:
            return parse_serial_screen(bytes(self.z.sio_tx[self.tx:]))
        return v9958_screen(self.z.vdp.vram, self.z.vdp.regs[23])

    def test_nested(self):
        z = self.start("l", name="session")
        self.reach("started")
        self.reach("pixels")
        self.assertEqual(self.screen()[0][:2], [('A', 1), ('B', 0)])
        self.assertEqual(z.vdp.vram[20*256+8], 0x7a)
        self.queue.extend(b"\x1b[A")
        self.reach("admitted", 1)
        self.reach("grandchild", 2)
        self.reach("child", 1)
        self.reach("parent")
        self.assertEqual("".join(c[0] for c in self.screen()[0][:5]), "ABCGD")
        self.assertEqual(z.vdp.vram[20*256+8], 0x7a)
        self.reach("fresh")
        self.assertEqual("".join(c[0] for c in self.screen()[0][:5]), "FRESH")
        self.assertEqual(z.vdp.vram[20*256+8], 0x44)
        saved = bytes(z.vdp.vram)
        self.reach("invalid")
        self.assertEqual(saved, bytes(z.vdp.vram))
        self.reach("records")
        self.assertEqual(self.screen()[1][:20], [('X', 0)]*20)
        self.reach("scrolled")
        self.assertEqual(z.vdp.regs[23], (35*8-4)&255)
        z.sio_rx.extend(b"\x1b\x1b\x1bS")
        self.reach("tee")
        self.assertTrue(bytes(z.sio_tx).endswith(b"MIRROR"))
        self.reach("done")
        self.finish(True)

    def test_overlay(self):
        z = self.start("v", name="bank")
        self.reach("started")
        before = tuple(z.mapper.entries[8:]), z.sp
        placement = (OUT / "bank/place/placement.txt").read_text()
        rooms = re.findall(r"permanent run .*room (\d+)", placement)
        self.assertGreaterEqual(int(rooms[0]), 7)
        self.assertEqual(int(rooms[1]), 7680)
        self.reach("verified")
        self.assertEqual((tuple(z.mapper.entries[8:]), z.sp), before)
        rows = self.screen()
        self.assertEqual("".join(c[0] for c in rows[0][:7]), "PREFIXZ")
        self.assertEqual(rows[5][:20], [('T', 0)]*20)
        for y in (10,11):
            self.assertEqual(rows[y][:3], [(c,1) for c in "EDG"])
        self.assertEqual(rows[6], [('R', 1)]*85)
        self.assertEqual("".join(c[0] for c in rows[8][:11]), "PREFIX-1ABC")
        self.reach("done")
        self.finish()

    def test_partial(self):
        self.start("d", name="session")
        self.reach("partial")
        self.queue.extend(b"\x1b[")
        self.reach("need_suffix", 1)
        self.queue.extend(b"A\x1bOZ")
        self.reach("done")
        self.finish()

    def test_integrity(self):
        for mode in "ahuzbs":
            with self.subTest(mode=mode):
                z = self.start(mode, mode == "s", "session")
                if mode == "u":
                    self.reach("lost")
                    def display():
                        v = z.vdp
                        writes = (v.vram_writes, v.reg_writes, v.addr_writes,
                                  v.indirect_writes, v.palette_writes, v.latch_writes)
                        return bytes(v.vram), bytes(v.regs), tuple(map(len, writes))

                    saved = display()
                    self.reach("denied")
                    self.assertEqual(saved, display())
                self.reach("done")
                if mode == "s":
                    self.assertEqual(bytes(z.vdp.vram), self.before)
                    self.assertEqual(bytes(z.sio_tx[self.tx:]), b"REMOTE")
                # Without its invitation z counts as a new root. It is refused,
                # but only after the reset of the display.
                self.finish(mode in "ahuz")

    def test_torn_requests(self):
        for offset in (0, 2, 3, 5, 7, 9, 11, 13, 15, 16, 24, 32):
            with self.subTest(offset=offset):
                z = self.start("N")
                z.phys[self.page+offset] ^= 255
                self.finish(True)
                self.assertIn("[exit 19]", self.r.trace(z))

    def test_torn_replies(self):
        for offset in (0, 2, 5, 7, 9, 13, 15, 16, 24, 32):
            with self.subTest(offset=offset):
                z = self.start("n")
                self.reach("done")
                self.reach("exit")
                self.assertEqual(z.mapper.entries[8], self.pages[0])
                at = z.pc + 13
                self.assertEqual(z.rd(at), 0xf7)
                self.assertIsNotNone(self.r.drive(z, 500000, {at}, lambda _:
                    True if z.mapper.dat_bank and z.mapper.entries[8]==self.pages[0] else None))
                self.assertEqual(z.phys[self.page], 0xa2)
                self.assertEqual(z.rd16(z.hl), 0)
                if offset == 13:
                    z.phys[self.page+13:self.page+15] = b"\xff\xff"
                else:
                    z.phys[self.page+offset] ^= 255
                self.finish(True)
                self.assertNotIn("[exit ", self.r.trace(z))

    def test_sequence_limit(self):
        z = self.start("E")
        self.reach("active")
        # First LD HL,(high) in con_offer, cross-checked against the increment.
        at, _ = self.marker("con_offer")
        pattern = re.search(rb"\x2a(..).{1,42}\x2a\1\x23\x22\1", self.data(at, 96), re.S)
        self.assertIsNotNone(pattern)
        addr = int.from_bytes(pattern[1], "little")
        self.assertEqual(z.rd16(addr), 1)
        z.wr(addr, 254)
        z.wr(addr+1, 255)
        self.reach("exhausted")
        self.reach("done")
        self.finish()

    def test_decoder(self):
        for serial in (False, True):
            for key, prefix, suffix in (("a", b"\x1b[A", b""), ("b", b"\x1b", b""),
                                        ("c", b"\x1b[2", b"~"), ("d", b"\x1bO", b"P"),
                                        ("e", b"\x1bOZ", b""), ("f", b"\0\xff", b"")):
                with self.subTest(serial=serial, key=key):
                    z = self.start("P"+key, serial)
                    self.reach("stage")
                    count = z.hid.hid_delivered
                    self.queue.extend(prefix)
                    self.reach("incoming", 1)
                    self.queue.extend(suffix)
                    self.reach("outgoing", 1)
                    self.queue.extend(prefix)
                    self.reach("returned")
                    self.queue.extend(suffix)
                    self.reach("exit")
                    self.assertEqual(z.hl, 0)
                    self.finish()
                    self.assertFalse(self.queue)
                    self.assertEqual(z.hid.hid_delivered-count, 0 if serial else 2*len(prefix+suffix))
                    if serial:
                        self.assertEqual(bytes(z.vdp.vram), self.before)

    def test_redirect(self):
        z = self.start("R")
        self.reach("before_route")
        self.queue.extend(b"\x1b[A")
        self.reach("routes")
        requests = len(z.hid.hid_requests)
        writes = len(z.vdp.vram_writes)
        pixels = bytes(z.vdp.vram)
        self.reach("absent")
        self.assertEqual((len(z.hid.hid_requests),len(z.sio_tx)), (requests,self.tx))
        self.queue.extend(b"K")
        z.sio_rx.extend(b"S")
        self.reach("restored")
        self.assertEqual(len(z.hid.hid_requests), requests+1)
        self.assertEqual(len(z.vdp.vram_writes), writes)
        self.assertEqual(bytes(z.vdp.vram), pixels)
        self.assertEqual(bytes(z.sio_tx[self.tx:]), b"serial-only")
        self.assertEqual(bytes(z.hid.fs2_files[("OUT.BIN",)]), b"A\0Z")
        self.reach("done")
        self.finish()

    def test_scan(self):
        z = self.start("I")
        self.reach("scan")
        z.sio_rx.extend(b"!"*158 + b"\x1b\x1b\x1b\xffQ")
        self.reach("bound")
        self.assertEqual(bytes(z.sio_rx), b"\x1b\xffQ")
        self.reach("held")
        self.assertEqual(bytes(z.sio_rx), b"Q")
        self.reach("drained")
        self.assertFalse(z.sio_rx)
        self.reach("done")
        self.finish()

    def test_tui(self):
        for serial in (False, True):
            with self.subTest(serial=serial):
                z = self.start("U" if serial else "T", serial)
                self.reach("blank")
                empty = [[(" ",0)]*85 for _ in range(26)]
                self.assertEqual(self.screen(), empty)
                for stage, x, cell in (("left", 0, ("A",0)), ("right", 84, ("X",0)),
                                       ("inverted", 84, ("X",1))):
                    self.reach(stage)
                    empty[25][x] = cell
                    self.assertEqual(self.screen(), empty)
                if serial:
                    self.reach("unsupported")
                    empty[25][84] = ("Y",1)
                    empty[24][0] = ("P",0)
                    self.assertEqual(self.screen(),empty)
                self.reach("upward")
                empty[25][84] = ("Y",1)
                empty[24], empty[25] = empty[25], [(" ",0)]*85
                self.assertEqual(self.screen(), empty)
                self.reach("downward")
                empty[24], empty[25] = empty[25], empty[24]
                self.assertEqual(self.screen(), empty)
                if serial:
                    self.assertEqual(bytes(z.vdp.vram), self.before)
                else:
                    self.reach("mice")
                    count = z.hid.mouse_commands
                    z.hid.mouse_reports.extend([None, (3,1,1,-18,30,-2), (3,1,0,0,0,0),
                                               (3,1,0,6,-8,0), None, (3,0,1,0,0,0)])
                    self.reach("mouse_end")
                    self.assertEqual(z.hid.mouse_commands-count, 6)
                    self.assertEqual(z.vdp.vram[0x1f206], 1)
                self.reach("done")
                if not serial:
                    self.assertEqual(z.vdp.vram[0x1f206], 2)
                self.finish()

    def test_vt(self):
        for serial in (False, True):
            with self.subTest(serial=serial):
                z = self.start("B", serial)
                self.reach("vt")
                if serial:
                    self.assertEqual(bytes(z.sio_tx[self.tx:]),
                        b"\x1b[2J\x1b[HABCD\x1b[2D\x1b[7mX\x1b[0mY\x1b[2;85HQR\x1b[4;1H12\b3\x1b[5;1H\tT")
                    self.tx = len(z.sio_tx)
                else:
                    rows = [[(" ",0)]*85 for _ in range(26)]
                    rows[0][:4] = [("A",0), ("B",0), ("X",1), ("Y",0)]
                    rows[1][84], rows[2][0] = ("Q",0), ("R",0)
                    rows[3][:2] = [("1",0), ("3",0)]
                    rows[4][8] = ("T",0)
                    self.assertEqual(self.screen(), rows)
                self.reach("rolled")
                if serial:
                    self.assertEqual(bytes(z.sio_tx[self.tx:]), b"\x1b[H" +
                                     b"".join(bytes([65+i%26])+b"\r\n" for i in range(62)))
                else:
                    rows = [[(" ",0)]*85 for _ in range(26)]
                    for i in range(25):
                        rows[i][0] = (chr(65+(i+37)%26),0)
                    self.assertEqual(self.screen(), rows)
                    self.assertEqual(z.vdp.regs[23], (37*8-4)&255)
                self.reach("done")
                self.finish()

    def test_exit(self):
        # Fault case corrupts the first SDK stream's handle only. The
        # production stream push must reach the real failed write once.
        for serial, fault in ((False,False),(True,False),(False,True)):
            with self.subTest(serial=serial, fault=fault):
                z = self.start("F", serial)
                self.reach("pending")
                files = z.hid.fs2_files
                self.assertFalse(files[("A.BIN",)] or files[("B.BIN",)])
                first = self.symbols["_kos_streams"]
                self.assertEqual(z.rd16(first+4), 512)
                if fault:
                    z.wr(first, 255)
                self.reach("exit")
                # Seed the first word to distinguish actual shared scratch
                # reuse from the final SYS_EXIT restage.
                addr = self.symbols["_kos_scratch"]
                z.wr(addr, 0xfe)
                z.wr(addr+1, 0xca)
                self.assertEqual(z.hl, 0x2345)
                rst = z.pc+13
                self.assertEqual(z.rd(rst), 0xf7)
                calls = {self.symbols["_"+s]:s for s in
                         ("console_flush","kos_stdio_flush_all","write","con_finish","xwrite")}
                low = z.sp
                ordered, scratch = [], set()
                for _ in range(1000000):
                    if z.mapper.dat_bank and z.mapper.entries[8]==self.pages[0]:
                        if 0xd000 <= z.sp <= 0xe000:
                            low = min(low,z.sp)
                        if z.pc == rst:
                            break
                        if z.pc in calls:
                            label = calls[z.pc]
                            ordered.append(label)
                            scratch.add(z.rd16(self.symbols["_kos_scratch"]))
                            if label == "kos_stdio_flush_all":
                                text = bytes(z.sio_tx[self.tx:]).decode() if serial else self.r.trace(z,self.since)
                                self.assertTrue(text.endswith("first-"), text)
                            if label == "con_finish":
                                self.assertEqual(bool(z.rd(first+3)&16), fault)
                                self.assertEqual(bytes(files[("A.BIN",)]), b"" if fault else bytes(range(256))*2)
                                self.assertEqual(bytes(files[("B.BIN",)]), b"second")
                    z.step()
                else:
                    self.fail("no SYS_EXIT")
                self.assertEqual(ordered, ["console_flush","kos_stdio_flush_all","write","write",
                                            "con_finish","xwrite","xwrite","xwrite"])
                self.assertIn(0xcafe, scratch)
                self.assertGreater(len(scratch), 1)
                self.assertEqual(z.rd16(z.hl), 0x2345)
                self.assertEqual(z.phys[self.page], 0xa2)
                self.assertLessEqual(0xe000-low+10,512)
                print("exit",serial,fault,"depth",0xe000-low,"scratch",sorted(scratch),ordered)
                self.finish()
                text = bytes(z.sio_tx).decode("latin1") if serial else self.r.trace(z)
                self.assertEqual(text.count("first-[exit 9029]"), 1)

    def test_partial_write(self):
        z = self.start("L")
        self.reach("short_write")
        # On the second chunk, invalidate the lazy SERIAL lookup's tag.
        # This fails before that chunk's first display write.
        self.reach("con_send")
        self.reach("con_send")
        slot = self.symbols["_con_serial"]
        old = z.rd(slot)
        self.assertGreater(old,0)
        z.wr(slot,255)
        self.reach("short_end")
        z.wr(slot,old)
        self.assertEqual(self.r.trace(z,self.since).count("Z"),128)
        self.reach("done")
        self.finish()

    def test_graphical_reader(self):
        self.exe, self.symbols = self.apps["input"]
        z = self.boot(False, {"INPUT.EXE": self.exe})
        self.queue.extend(b"/fs/input.exe\r")
        for label in ("key_poll", "exit"):
            at, code = self.marker(label)
            def hit(_):
                if (z.mapper.dat_bank and z.mapper.entries[8] != self.shell
                        and self.data(at, 8) == code):
                    return True
            self.assertIsNotNone(self.r.drive(z, 50000000, watch={at}, hook=hit))
            if label == "key_poll":
                self.queue.extend(b"X")
                z.step()
        self.assertEqual(z.hl, ord("X"))
        self.r.pump(z)
        self.prompt()
        self.restored()
        self.assertEqual(self.r.trace(z).count("[exit 88]"), 1)

    def test_parent_readers(self):
        for mode, report in (("H", "[exit 65534]"), ("J", "[exit 65531]"),
                             ("M", "exec: exit status 0xFFFE")):
            with self.subTest(mode=mode):
                monitor = mode == "M"
                z = self.start(mode, monitor=monitor)
                self.reach("prefix")
                self.queue.extend(b"r" if monitor else b"p")
                self.queue.extend(b"\r" if monitor else b"wd\r")
                expect = "system: abi" if monitor else "pwd\n/\n/> "
                self.r.run_to(z,expect,since=self.since)
                trace = self.r.trace(z,self.since)
                self.assertEqual(trace.count("ONE"),1)
                self.assertEqual(trace.count(report),1)
                if monitor:
                    self.r.run_to(z,"Z80> ",since=self.since)
                    self.queue.extend(b"q\r")
                self.finish()

    def test_lost_after_exec(self):
        z = self.start("Y")
        self.reach("active")
        slot = self.r.nucleus(self.r.syms["_irq_registry_handlers"]) + 12
        holder = bytes(z.phys[slot:slot+2])
        self.assertNotEqual(holder,bytes(2))
        self.reach("entry",1)
        self.reach("exit",1)
        self.assertEqual(z.hl,65534)
        self.reach("con_resume")
        self.assertFalse(z.vdp.regs[1]&32)
        self.assertEqual(bytes(z.phys[slot:slot+2]),bytes(2))
        # Simulate an occupied IRQ source while the parent attempts to
        # acquire VIDEO. No frame can be delivered with IE0 disabled.
        z.phys[slot:slot+2] = holder
        self.reach("no_custody")
        self.assertEqual(bytes(z.phys[slot:slot+2]),holder)
        z.phys[slot:slot+2] = bytes(2)
        self.reach("exit")
        self.assertEqual(z.hl,65534)
        self.finish(True)
        trace = self.r.trace(z)
        self.assertEqual(trace.count("ONCE"),1)
        self.assertEqual(trace.count("[exit 65534]"),1)

    def test_stale_carrier_on_reuse(self):
        z = self.start("n")
        old = self.data(64,12)
        page = self.pages[0]
        self.reach("done")
        self.finish()
        self.queue.extend(b"/fs/checks.exe N\r")
        self.reach("entry")
        current = self.data(64,12)
        self.assertEqual((z.mapper.entries[8],current[:6]),(page,old[:6]))
        self.assertNotEqual(current[6:8],old[6:8])
        for i,byte in enumerate(old):
            z.wr(64+i,byte)
        self.reach("exit")
        self.assertEqual(z.hl,19)
        self.finish()
        self.assertEqual(self.r.trace(z).count("[exit 19]"),1)

    def test_degraded_mouse(self):
        z = self.start("D")
        self.reach("degraded")
        before = z.hid.mouse_commands
        z.hid.mouse_reports.extend(["unknown","transport",(3,0,0,-5,9,0)])
        self.reach("backoff")
        self.assertEqual(z.hid.mouse_commands-before,2)
        self.assertEqual(len(z.hid.mouse_reports),1)
        self.reach("done")
        self.assertEqual(z.hid.mouse_commands-before,3)
        self.assertFalse(z.hid.mouse_reports)
        self.finish()
