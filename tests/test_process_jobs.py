"""Observe the production serial shell, IOC-FAT launcher, CTC and user code."""
from pathlib import Path
import statistics
import subprocess
import sys
import tempfile
import unittest

from replay import ProductionConsoleReplay
from z80sim import read_symbols, CPU_HZ, StopSet, Z80

ROOT = Path(__file__).resolve().parents[1]


class IdleCore(unittest.TestCase):
    @staticmethod
    def cpu(first):
        z = Z80(b"", b"")
        z.mapper.entries[:] = list(range(128, 144))
        z.mapper.map_enable = 1
        z.mapper.dat_bank = 0
        z.im, z.i, z.sp = 2, 0x12, 0x8000
        z.wr(0, first)
        z.wr(1, 0x76)
        z.wr(0x1204, 0x34)
        z.wr(0x1205, 0x56)
        z.assert_int(4)
        z.run(2)
        return z

    def test_masked_halt_and_nmi(self):
        z = self.cpu(0xf3)
        z.run(100)
        self.assertTrue(z.halted and z.int_pending)
        z.nmi_pending = True
        z.step()
        self.assertEqual((z.pc, z.rd16(z.sp)), (0x66, 2))
        self.assertTrue(z.int_pending and not z.halted and not z.iff1)

    def test_pending_int_after_ei_halt(self):
        z = self.cpu(0xfb)
        self.assertTrue(z.halted and z.int_pending)
        z.step()
        self.assertEqual((z.pc, z.rd16(z.sp)), (0x5634, 2))
        self.assertFalse(z.int_pending or z.halted or z.iff1)


class JobReplay(unittest.TestCase):
    def setUp(self):
        self.r = ProductionConsoleReplay.open("build-serial", "konaos-serial.bin")
        spin = ROOT / "build/sys/user/spin"
        self.counter = read_symbols(str(spin / "spin.map"))["_spin_counter"]
        self.z = self.r.make_cpu(files={"SPIN.EXE": spin.with_suffix(".exe").read_bytes()})

    def read(self, name):
        return self.r.nucleus_bytes(self.z, self.r.syms[name], 1)[0]

    def table(self):
        page = self.r.nucleus_bytes(self.z, self.r.syms["_sr_home"]+2, 1)[0]
        return page << 13

    def progress(self):
        page = self.z.phys[self.table() + 256 + 21]
        at = (page << 13) + self.counter
        return int.from_bytes(self.z.phys[at:at+2], "little")

    def diagnostics(self):
        z = self.z
        return (f"T={z.tstates} PC={z.pc:04x} SP={z.sp:04x} IFF={z.iff1} "
                f"pid={self.read('_process_running_pid')} tick={self.read('_process_clock')} "
                f"DAT={self.r.nucleus_bytes(z, 0xef10, 16).hex()} "
                f"states={[z.phys[self.table()+i*256+49] for i in range(3)]} "
                f"tail={bytes(z.sio_tx)[-180:]!r}")

    def until(self, expected, send=b"", limit=10_000_000):
        """Time to the exact instruction that writes the final SIO data byte."""
        z = self.z
        start = z.tstates
        offset = len(z.sio_tx)
        z.sio_rx.extend(send)
        while limit > 0:
            reason, done = z.run(limit, out_port=0x22)
            limit -= done
            if reason == "out" and bytes(z.sio_tx[offset:]).endswith(expected):
                return z.tstates - start
        self.fail(f"waiting for {expected!r} after {send!r}: {self.diagnostics()}")

    def start_input_probe(self, serial):
        """Stop at a real, newly armed shell wait at detached idle."""
        if serial:
            self.until(b"/> ", limit=60_000_000)
        else:
            from tests.test_production_shell import ProductionShellReplay
            self.r = ProductionShellReplay.open("build", "konaos.bin")
            self.z = self.r.make_cpu(True)
            self.r.run_to(self.z, "/> ")
        z = self.z
        self.assertEqual(z.run(2_000_000, halt=True)[0], "halt")
        self.assertEqual(self.read("_process_input"), 2 if serial else 72)
        self.assertEqual(self.read("_process_running_pid"), 255)
        self.assertEqual(self.read("_process_age"), 0)
        self.assertEqual(z.phys[self.table()+49], 4)

    def state_byte(self, pointer):
        virtual = int.from_bytes(self.r.nucleus_bytes(self.z, self.r.syms[pointer], 2),
                                 "little")
        self.assertTrue(0xa000 <= virtual < 0xc000)
        return self.r.driver_physical(self.z, virtual)

    def probe_tick(self, ready=False):
        """Run through a full CTC2 return. Trap any unexpected policy call."""
        z, r = self.z, self.r
        entry = r.syms["irq_ctc2_stub"]
        self.assertEqual(z.run(500_000, StopSet([entry]))[0], "stop")
        before = tuple(z.mapper.entries)
        traffic = len(z.hid.requests), z.hid.data_reads
        stops = StopSet([r.syms["_kos_service_invoke"]])
        outcome = z.run(100_000, stops, halt=True)[0]
        self.assertEqual(outcome, "stop" if ready else "halt")
        self.assertEqual((len(z.hid.requests), z.hid.data_reads), traffic)
        self.assertEqual(tuple(z.mapper.entries), before)
        self.assertEqual(r.nucleus_bytes(z, 0xef10, 16), bytes(before))
        if ready:
            self.assertEqual(z.a, 0xf9)

    def test_held_serial_is_quiet_until_release(self):
        self.start_input_probe(True)
        z = self.z
        held = self.state_byte("_input_serial_hold")
        z.phys[held] = 1
        z.sio_rx.extend(b"x")
        reads = []
        original = z.io_in
        def observe(port):
            if port & 255 in (0x22, 0x23):
                reads.append(port & 255)
            return original(port)
        z.io_in = observe
        self.probe_tick()
        self.assertEqual(reads, [])
        z.phys[held] = 0
        self.probe_tick(True)
        self.assertEqual(reads, [0x23])
        self.assertEqual(z.sio_rx, b"x")

    def test_unclaimed_service_failure_has_no_mouse_repair(self):
        self.start_input_probe(False)
        z = self.z
        keyboard = self.state_byte("_input_keyboard")
        # A direct mouse read failed before any notification claim.
        # The only possible asserted source is still the keyboard.
        z.hid.level = z.phys[keyboard + 52] = 77
        z.phys[keyboard + 54] = 1
        z.hid.hid_queue.extend(b"x")
        self.probe_tick(True)
        self.assertEqual(self.read("_input_work"), 0)
        self.assertTrue(z.e & 4)
        self.assertEqual(bytes(z.hid.hid_queue), b"x")

    def test_ioc_busy_release_and_buffered_input(self):
        self.start_input_probe(False)
        z = self.z
        keyboard = self.state_byte("_input_keyboard")
        busy = self.state_byte("_input_ioc_busy")
        z.phys[keyboard+4:keyboard+6] = bytes([3, 8])
        z.phys[busy] = 1
        # A selected WR5 must survive an interrupt and an inconclusive
        # busy probe. Reset Ext/Status would overwrite it if attempted.
        z.hid.ctrl_write(5)
        self.assertEqual(z.hid.ptr, 5)
        self.probe_tick()
        self.assertEqual(z.hid.ptr, 5)
        self.assertEqual(bytes(z.phys[keyboard+4:keyboard+6]), bytes([3, 8]))
        z.hid.ctrl_write(0)
        z.phys[busy] = 0
        self.probe_tick()
        self.assertEqual(bytes(z.phys[keyboard+4:keyboard+6]), bytes(2))
        z.phys[busy] = z.phys[keyboard+3] = 1
        self.probe_tick(True)
        self.assertEqual(z.phys[keyboard+3], 1)

    def test_healthy_keyboard_retry_and_serial_rescue(self):
        for serial in (True, False):
            with self.subTest(serial=serial):
                self.start_input_probe(serial)
                self.assertEqual(self.read("_process_limit"), 64)
                for tick in range(64):
                    self.probe_tick(tick == 63)
        self.start_input_probe(False)
        z = self.z
        held = self.state_byte("_input_serial_hold")
        z.sio_rx.extend(b"\x1b\x1b\x1bx")
        z.phys[held] = 1
        self.probe_tick()
        z.phys[held] = 0
        self.probe_tick(True)
        self.assertEqual(z.sio_rx, b"\x1b\x1b\x1bx")
        # The foreground console alone owns gesture and byte consumption.
        self.r.pump(z)
        since = len(z.glyphs)
        self.assertIsNotNone(self.r.drive(z, 2_000_000, every=32,
            tick=lambda _: "x" in self.r.trace(z, since)))
        self.assertFalse(z.sio_rx)

    def test_retained_serial_owner_and_hid_are_distinct(self):
        self.start_input_probe(False)
        z = self.z
        rescue = self.state_byte("_input_serial_rescue")
        z.phys[rescue] = 16  # HELD without OWNER does not qualify.
        self.probe_tick()
        z.phys[rescue] = 4
        z.hid.hid_queue.extend(b"h")
        self.probe_tick()
        value = 4 | 16 | (ord("x") << 5)
        z.phys[rescue:rescue+2] = value.to_bytes(2, "little")
        self.probe_tick(True)
        self.assertEqual(bytes(z.hid.hid_queue), b"h")
        self.assertEqual(bytes(z.phys[rescue:rescue+2]), value.to_bytes(2, "little"))

    def test_post_error_short_arm_survives_low_sample(self):
        self.start_input_probe(False)
        z = self.z
        keyboard = self.state_byte("_input_keyboard")
        z.hid.hid_queue.extend(b"x")
        z.hid.hid_faults.append("status")
        self.probe_tick(True)
        self.assertEqual(z.run(500_000, halt=True)[0], "halt")
        self.assertEqual(z.phys[keyboard+5], 4)
        self.assertEqual(self.read("_process_limit"), 16)
        z.hid.hid_queue.clear()
        self.probe_tick()
        self.assertEqual(bytes(z.phys[keyboard+4:keyboard+6]), bytes(2))
        self.assertEqual(self.read("_process_limit"), 16)
        for tick in range(1, 16):
            self.probe_tick(tick == 15)
        self.assertEqual(z.run(500_000, halt=True)[0], "halt")
        self.assertEqual(self.read("_process_limit"), 64)

    def test_stuck_doorbell_defers_until_fallback(self):
        self.start_input_probe(False)
        z = self.z
        keyboard = self.state_byte("_input_keyboard")
        z.hid.doorbell = True
        z.phys[keyboard+4:keyboard+6] = bytes([3, 8])
        # A different reader can fail while a healthy long wait is live.
        # Shorten that deadline once, without granting a foreground turn.
        self.probe_tick(True)
        self.assertEqual(z.run(500_000, halt=True)[0], "halt")
        self.assertEqual(self.read("_process_running_pid"), 255)
        self.assertEqual(self.read("_process_limit"), 16)
        for tick in range(16):
            self.probe_tick(tick == 15)
            self.assertEqual(bytes(z.phys[keyboard+4:keyboard+6]), bytes([3, 8]))
        self.assertEqual(z.run(500_000, halt=True)[0], "halt")
        self.assertLess(z.phys[keyboard+4], 3)
        self.assertEqual(self.read("_process_input"), 8)

    def test_record_map(self):
        # Observe channel replies, both shared gate tails, and idle. In
        # particular the banner visits both the copy and provider writers.
        z = self.z
        self.until(b"drivers: ready")
        stops = StopSet([self.r.syms[name] for name in
                         ("kos_call_exit", "kos_gate_exit_tail", "irq_resume_context")])
        seen = set()
        for _ in range(5000):
            reason, _ = z.run(500_000, stops, check_first=False, halt=True)
            if reason == "halt":
                break
            self.assertEqual(reason, "stop", self.diagnostics())
            seen.add(z.pc)
            self.assertEqual(self.r.nucleus_bytes(z, 0xef15, 1)[0],
                             self.r.nucleus_bytes(z, self.r.syms["_sr_home"]+2, 1)[0],
                             self.diagnostics())
        self.assertIn(self.r.syms["kos_call_exit"], seen)
        self.assertIn(self.r.syms["kos_gate_exit_tail"], seen)
        self.assertTrue(z.halted)
        self.assertEqual(z.phys[self.table()+49], 4)

    def test_idle_timer(self):
        # An actual EI, HALT must admit the next CTC, even without input.
        self.until(b"/> ", limit=60_000_000)
        z = self.z
        self.assertEqual(z.run(500_000, halt=True)[0], "halt")
        ticks = self.read("_process_clock")
        count = z.ctc.expiries[2]
        z.run(40_000)
        self.assertGreater(z.ctc.expiries[2], count)
        self.assertEqual(self.read("_process_running_pid"), 255)
        self.assertEqual(z.phys[self.table()+49], 4)
        self.assertNotEqual(self.read("_process_clock"), ticks,
                            f"EI delay {z.ei_delay}, halted {z.halted}, {self.diagnostics()}")

    def search_boot(self):
        spin = (ROOT / "build/sys/user/spin.exe").read_bytes()
        self.z = self.r.make_cpu(files={"SPIN.EXE": spin, "BIN/LATER.EXE": spin})
        self.until(b"/> ", limit=60_000_000)

    def test_exclusive_search(self):
        for command in (b"SPIN", b"LATER"):
            with self.subTest(command=command):
                self.search_boot()
                self.until(b"[job 1]", b"bg /fs/SPIN.EXE\r", limit=60_000_000)
                self.until(b"/> ")
                z = self.z
                # The shell can emit the prompt before the first dispatch
                # of its background process. Observe that launch separately.
                z.run(200_000)
                before = self.progress()
                z.run(150_000)
                self.assertNotEqual(self.progress(), before)
                z.sio_rx.extend(b"exclusive " + command + b"\r")
                stops = StopSet([self.r.syms["_kos_process_launch"]])
                self.assertEqual(z.run(60_000_000, stops)[0], "stop", self.diagnostics())
                self.assertEqual(self.read("_process_running_pid"), 2)
                self.assertEqual(z.phys[self.table()+512+76], 2)
                self.assertEqual(self.read("_process_peers"), 0)
                before = self.progress()
                z.run(250_000)
                self.assertEqual(self.progress(), before)

    def test_background_search(self):
        self.search_boot()
        self.until(b"command not found", b"bg FOO.APP\r", limit=60_000_000)
        self.until(b"/> ")
        self.until(b"[job 1]", b"bg LATER\r", limit=60_000_000)
        self.until(b"/> ")
        before = self.progress()
        self.z.run(150_000)
        self.assertNotEqual(self.progress(), before)

    def test_background_app(self):
        """A sealed APP starts from its extent, by bare name and by path."""
        spin = ROOT / "build/sys/user/spin.exe"
        packer = next((ROOT / "build/sys").glob("kos-sdk-*/tools/apppack.py"))
        with tempfile.TemporaryDirectory() as folder:
            packed = Path(folder) / "SPIN.APP"
            subprocess.run([sys.executable, str(packer), str(spin),
                            str(packed), "--name", "Spin", "--version", "1.0"],
                           check=True, capture_output=True)
            app = packed.read_bytes()
        bad = app[:600] + bytes(len(app) - 600)
        for command in (b"bg LATER\r", b"bg /fs/BIN/LATER.APP\r"):
            with self.subTest(command=command):
                self.z = self.r.make_cpu(files={"BIN/LATER.APP": app, "BAD.APP": bad})
                self.until(b"/> ", limit=60_000_000)
                self.until(b"BAD.APP: invalid APP", b"bg BAD.APP\r", limit=60_000_000)
                self.until(b"/> ")
                self.until(b"[job 1]", command, limit=60_000_000)
                self.until(b"/> ")
                self.until(b"[job 1] running LATER.", b"jobs\r", limit=60_000_000)
                self.until(b"/> ")
                self.z.run(3_000_000)
                before = self.progress()
                self.z.run(150_000)
                self.assertNotEqual(self.progress(), before)

    def test_jobs_list(self):
        """Names follow their jobs when an earlier one is collected."""
        user = ROOT / "build/sys/user"
        self.z = self.r.make_cpu(files={"WAIT.EXE": (user / "zwait.exe").read_bytes(),
                                        "SPIN.EXE": (user / "spin.exe").read_bytes()})
        self.until(b"/> ", limit=60_000_000)
        self.until(b"no jobs\r\n", b"jobs\r", limit=60_000_000)
        self.until(b"usage: jobs\r\n", b"jobs x\r", limit=60_000_000)
        self.until(b"/> ")
        self.until(b"[job 1]", b"bg /fs/WAIT.EXE\r", limit=60_000_000)
        self.until(b"/> ")
        self.until(b"[job 2]", b"bg SPIN\r", limit=60_000_000)
        self.until(b"[job 1 exit 0]", limit=60_000_000)
        self.until(b"/> ")
        offset = len(self.z.sio_tx)
        self.until(b"/> ", b"jobs\r", limit=60_000_000)
        text = bytes(self.z.sio_tx[offset:])
        self.assertRegex(text, rb"(?i)\[job 2\] running SPIN\.EXE\r\n")
        self.assertNotIn(b"WAIT", text)

    def test_kill(self):
        """End jobs by number, both while loading and while computing."""
        self.until(b"/> ", limit=60_000_000)
        pages = self.r.syms["_kos_page_owner"]
        owners = self.r.nucleus_bytes(self.z, pages, 128)
        for line, error in ((b"kill", b"usage: kill JOB\r\n"), (b"kill x", b"usage: kill JOB\r\n"),
                            (b"kill 1", b"kill: 1: not found\r\n"), (b"kill 0", b"kill: 0: not found\r\n")):
            self.until(error, line + b"\r", limit=60_000_000)
            self.until(b"/> ")
        for settle in (0, 20_000, 3_000_000):
            with self.subTest(settle=settle):
                self.until(b"[job 1]", b"bg /fs/SPIN.EXE\r", limit=60_000_000)
                self.until(b"[job 2]", b"bg /fs/SPIN.EXE\r", limit=60_000_000)
                self.until(b"/> ")
                self.z.run(settle or 1)
                self.until(b"[job 2 killed]\r\n/> ", b"kill 2\r", limit=60_000_000)
                self.until(b"[job 1] running", b"jobs\r", limit=60_000_000)
                self.until(b"background jobs running", b"exit\r", limit=60_000_000)
                self.until(b"[job 1 killed]\r\n/> ", b"kill 1\r", limit=60_000_000)
                self.until(b"no jobs\r\n/> ", b"jobs\r", limit=60_000_000)
                self.assertEqual(self.r.nucleus_bytes(self.z, pages, 128), owners)
                self.assertFalse(any(self.z.hid.fs2_slots))

    def mail_boot(self, *others):
        user = ROOT / "build/sys/user"
        self.z = self.r.make_cpu(files={name.upper() + ".EXE": (user / (name + ".exe")).read_bytes()
                                        for name in ("zmail",) + others})
        self.until(b"/> ", limit=60_000_000)

    def test_mail_burst(self):
        """2000 numbered messages through an eight-place ring, no polling."""
        self.mail_boot()
        self.until(b"[job 1]", b"bg /fs/ZMAIL.EXE serve\r", limit=60_000_000)
        self.until(b"/> ")
        self.z.run(3_000_000)
        self.until(b"[job 2]", b"bg /fs/ZMAIL.EXE burst\r", limit=60_000_000)
        start = self.z.tstates
        offset = len(self.z.sio_tx)
        while bytes(self.z.sio_tx[offset:]).count(b" exit ") < 2:
            self.assertLess(self.z.tstates - start, 600_000_000, self.diagnostics())
            self.z.run(500_000)
        print("mail burst", (self.z.tstates - start) * 1000 / CPU_HZ, "ms")
        self.assertIn(b"[job 1 exit 0]", self.z.sio_tx[offset:])
        self.assertIn(b"[job 2 exit 0]", self.z.sio_tx[offset:])

    def test_mail_death_of_an_unrelated_program(self):
        self.mail_boot()
        for job, mode in enumerate((b"serve", b"idle", b"watch"), 1):
            self.until(b"[job %d]" % job, b"bg /fs/ZMAIL.EXE " + mode + b"\r", limit=60_000_000)
            self.until(b"/> ")
            self.z.run(12_000_000)
        offset = len(self.z.sio_tx)
        self.z.sio_rx.extend(b"kill 2\r")
        self.z.run(60_000_000)
        out = bytes(self.z.sio_tx[offset:])
        self.assertIn(b"[job 2 killed]", out)
        self.assertIn(b"[job 3 exit 0]", out)
        self.until(b"[job 1 killed]", b"kill 1\r", limit=60_000_000)

    def test_mail_naps(self):
        self.mail_boot()
        self.until(b"[job 1]", b"bg /fs/ZMAIL.EXE nap\r", limit=60_000_000)
        spent = self.until(b"[job 1 exit 0]", limit=60_000_000) * 1000 / CPU_HZ
        print("500 ticks of naps", spent, "ms")
        # 3.2 s, the loading and one keyboard deadline of the shell.
        self.assertTrue(3190 < spent < 4000, spent)

    def test_mail_sleepers_get_no_turn(self):
        """Count a compute loop alone, then beside two armed programs."""
        counts = []
        for sleepers in (False, True):
            self.mail_boot("spin")
            self.until(b"[job 1]", b"bg /fs/SPIN.EXE\r", limit=60_000_000)
            self.until(b"/> ")
            if sleepers:
                self.until(b"[job 2]", b"bg /fs/ZMAIL.EXE serve\r", limit=60_000_000)
                self.until(b"/> ")
                self.z.run(12_000_000)
                self.until(b"[job 3]", b"bg /fs/ZMAIL.EXE idle\r", limit=60_000_000)
                self.until(b"/> ")
            self.z.run(12_000_000)
            if sleepers:
                self.assertEqual([self.z.phys[self.table() + pid * 256 + 49] for pid in (2, 3)], [4, 4])
                before = [self.z.phys[self.table()+pid*256:self.table()+pid*256+19] for pid in (2, 3)]
            total, last, start = 0, self.progress(), self.z.tstates
            while self.z.tstates - start < 20_000_000:
                self.z.run(20_000)
                now = self.progress()
                total += (now - last) & 0xffff
                last = now
            if sleepers:
                self.assertEqual(before, [self.z.phys[self.table()+pid*256:self.table()+pid*256+19]
                                          for pid in (2, 3)])
            counts.append(total / (self.z.tstates - start))
        print("spin alone, with sleepers", counts, counts[1] / counts[0])
        # The shell polls each job at its own keyboard deadline, 0.2 % per job.
        # The sleepers get no turn at all.
        self.assertGreater(counts[1], counts[0] * 0.99)
        for job in (2, 3):
            self.until(b"[job %d killed]" % job, b"kill %d\r" % job, limit=60_000_000)

    def test_exclusive_shell_discards_held_on_exit(self):
        self.until(b"/> ", limit=60_000_000)
        self.until(b"/> ", b"exclusive /system/shell.exe\r", limit=60_000_000)
        self.until(b"[job 2]", b"bg /fs/SPIN.EXE\r", limit=60_000_000)
        self.until(b"/> ")
        self.assertEqual(self.z.phys[self.table()+512+49], 6)
        self.until(b"[job 2] held    SPIN.EXE\r\n", b"jobs\r", limit=60_000_000)
        self.until(b"kill: 2: not started\r\n", b"kill 2\r", limit=60_000_000)
        self.until(b"/> ")
        self.until(b"/> ", b"exit\r", limit=60_000_000)
        self.assertEqual(self.read("_process_running_pid"), 0)
        self.assertEqual([self.z.phys[self.table()+pid*256+49] for pid in (1, 2)], [0, 0])
        self.assertNotIn(b"background jobs running", bytes(self.z.sio_tx))
        self.until(b"/> ", b"/system/shell.exe\r", limit=60_000_000)
        pid = self.read("_process_running_pid")
        self.assertEqual(self.z.phys[self.table()+pid*256+76], 255)

    def test_warning_before_exit(self):
        self.until(b"/> ", limit=60_000_000)
        self.until(b"[job 1]", b"bg /fs/SPIN.EXE\r", limit=60_000_000)
        self.until(b"/> ")
        before = self.progress()
        self.until(b"background jobs running", b"exit\r", limit=60_000_000)
        self.until(b"/> ")
        self.assertNotEqual(self.progress(), before)
        self.assertEqual(self.z.phys[self.table()+49], 1)

    def test_sdk_event_only_background_job(self):
        image = ROOT / "build/sys/user/zwait.exe"
        self.z = self.r.make_cpu(files={"WAIT.EXE": image.read_bytes()})
        self.until(b"/> ", limit=60_000_000)
        self.until(b"[job 1]", b"bg /fs/WAIT.EXE\r", limit=60_000_000)
        for _ in range(1000):
            self.z.run(256)
            if self.read("_kos_event_sleeping") == 2:
                break
        self.assertEqual(self.read("_kos_event_sleeping"), 2, self.diagnostics())
        child = self.table() + 256
        self.assertEqual(self.z.phys[child+49], 4)
        self.assertEqual(bytes(self.z.phys[child+81:child+83]), bytes(2))
        self.until(b"[job 1 exit 0]", limit=6_000_000)
        self.assertEqual(self.read("_kos_event_sleeping"), 0)

    def test_job_prompt(self):
        """Reprint once per completion batch, retaining pending input and CWD."""
        from tests.test_production_shell import ProductionShellReplay
        files = {"WAIT.EXE": (ROOT / "build/sys/user/zwait.exe").read_bytes()}
        for serial in (True, False):
            for jobs, prefix in ((1, ""), (2, "pw")):
                with self.subTest(serial=serial, jobs=jobs):
                    self.r = (ProductionConsoleReplay.open("build-serial", "konaos-serial.bin")
                              if serial else ProductionShellReplay.open("build", "konaos.bin"))
                    z = self.z = self.r.make_cpu(True, files)
                    if serial:
                        self.until(b"/> ", limit=60_000_000)
                    else:
                        self.r.run_to(z, "/> ")
                    queue = z.sio_rx if serial else z.hid.hid_queue
                    queue.extend(("cd /system\r" + "bg /fs/WAIT.EXE\r" * jobs + prefix).encode())
                    z.run(4_000_000)

                    def shown():
                        return (bytes(z.sio_tx).decode("latin1").replace("\r", "")
                                if serial else self.r.trace(z))

                    text = shown()
                    print("completion", serial, jobs, repr(text[-210:]))
                    for slot in range(1, jobs + 1):
                        self.assertEqual(text.count(f"[job {slot} exit "), 1, text)
                        self.assertEqual(z.phys[self.table()+slot*256+49], 0)
                    # Both jobs open a timer but only one can subscribe.
                    # Either slot can reach NOTIFY first after loading.
                    outcomes = [int(text.split(f"[job {slot} exit ", 1)[1].split("]", 1)[0])
                                for slot in range(1, jobs + 1)]
                    self.assertEqual(sorted(outcomes), [0] if jobs == 1 else [0, 1], text)
                    self.assertTrue(text.endswith("]\n/system> " + prefix), text)
                    self.assertNotIn("/system> /system> ", text)
                    queue.extend(("pwd"[len(prefix):] + "\r").encode())
                    z.run(500_000)
                    self.assertTrue(shown().endswith("pwd\n/system\n/system> "), shown())
                    self.assertEqual(shown().count(" exit "), jobs)

    def test_background(self):
        self.until(b"/> ", limit=60_000_000)
        print("prompt", self.diagnostics())
        self.z.run(100_000)
        self.until(b"EXE", b"bg /fs/SPIN.EXE")
        loading = self.until(b"/> ", b"\r", limit=60_000_000)
        self.assertIn(b"[job 1]", bytes(self.z.sio_tx), self.diagnostics())
        print("launch through prompt T", loading, self.diagnostics())
        samples = []
        counts = []
        for index, byte in enumerate(b"abcdefghijklmnopqrstuvwxyz0123456789"):
            self.z.run(41000 + (index * 13571) % 38003)
            counts.append(self.progress())
            ch = bytes([byte])
            samples.append(self.until(ch, ch))
        print("echo T", samples, "median", statistics.median(samples),
              "max", max(samples), "ms", max(samples)*1000/CPU_HZ)
        deltas = [(b-a) & 65535 for a,b in zip(counts, counts[1:])]
        print("spin", counts, "increments", sum(deltas), self.diagnostics())
        self.assertGreater(min(deltas), 0)
        self.assertTrue(all(d < 40000 for d in deltas))
        self.assertEqual(self.z.phys[self.table()+256+81:self.table()+256+83], bytes(2))


if __name__ == "__main__":
    unittest.main()
