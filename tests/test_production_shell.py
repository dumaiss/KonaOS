#!/usr/bin/env python3
"""The Zephyr-80 production image booting via the shell override.

The image (`make `, build/konaos.bin) runs on the
simulator's board with the production peers: the V9958 console, the
IOC (keyboard input, the card behind IOC-FAT, the reset command) and the
CTC. The resident drivers load their linked bindings, the
launcher samples the Escape override and starts /system/shell.exe from the
store; the tests type at the shell through the keyboard lane and read
the screen back.

What they pin (architecture 2.7.6): the boot to the prompt with and
without a card, the shell's built-in commands, an EXE from the store and
one from the card returning their exit status, the CWD a child inherits,
IPC data through a driver read (a file on the card), SYS_REBOOT through
the IOC back to the pass-mode ROM view and a second boot, and the page
counts after a program ran ten times.  TestCacheDelivery pins an IOC-FAT
cache hit's single copy from the cache to the caller and the coherence
around it; TestLoaderCacheHits the EXE loader's cache hits.  TestIpcCost runs one null call and
one 512-byte driver read on the production image with the same
harness (the T-states are informational; the test checks the results).

The named build artifacts are required prerequisites.
"""

import collections
import json
import os
import struct
import sys
import unittest
from tests.required import require

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)

from replay import (STEP_LIMIT, ConsoleReplay, Board,  # noqa: E402
                    v9958_screen)
from z80sim import IocCommandPeer, StopSet  # noqa: E402

SYSTEM_DIR = "build"
SYSTEM_IMAGE = "konaos.bin"
SYSTEM_MAP = "konaos.map"

PAGE = 0x2000
SET0_PAGES = (0x83, 0x84)       # memory.inc KOS_COLD_FIRST_PAGE, set 0
FIXED_PAGES = (0x81, 0x82)      # system entries 1-2
SRAM_FIRST, SRAM_PAGES = 0x80, 0x80
BOOT_SIO = (b"KonaOS 1.0.0\r\n"
            b"platform: Zephyr-80\r\n"
            b"kernel entry: OK\r\n"
            b"serial: OK\r\n"
            b"drivers: ready\r\n")
NO_CARD_PROMPT = "/system> "
CARD_PROMPT = "/> "
NO_FILESYSTEM = "shell: no filesystem, starting in /system"
STOP = 0x5F00                   # the ISR stack's base: never code

SYS_BIND = 0x06
RST20 = 0xE7                    # the channel call
KFS_O_READ = 0x01
KFILE_OP_READ, KFILE_OP_SEEK = 0, 2
KJOY_OP_READ = 0
KVIDEO_OP_EPOCH = 8
# Buffer directions as these tests name them, and the buffer word's
# direction field each one means (abi/kos/ipc.h KOS_IPC_DIR_*).
DESC_IN, DESC_OUT, DESC_NONE = 0, 1, 0xFF
BUFFER_DIR = {DESC_IN: 1, DESC_OUT: 2}


def buffer_word(length, direction):
    """The IY buffer word for a buffer of `length` bytes (0: none)."""
    if direction == DESC_NONE or length == 0:
        return 0
    return (BUFFER_DIR.get(direction, direction) << 14) | length


class ShellReplay(ConsoleReplay):
    """A production image at its shell prompt, on the simulated board."""

    @staticmethod
    def check(condition, message=""):
        if not condition:
            raise AssertionError(message)

    def type_line(self, z, line, expect):
        since = len(z.glyphs)
        z.hid.hid_queue.extend(line.encode("ascii") + b"\r")
        self.run_to(z, expect, since=since)
        return self.trace(z, since)

    def idle(self, z):
        """Pause in the shell after its real idle wait and timer fallback.

        The kernel idles on a system stack. Resume through the acknowledged
        gate before callers inspect or replace the shell program's bytes.
        """
        reason, _ = z.run(STEP_LIMIT, halt=True)
        self.check(reason == "halt", reason)
        if not z.mapper.dat_bank:
            reason, _ = z.run(STEP_LIMIT, StopSet([self.syms["irq_resume_context"]]))
            self.check(reason == "stop", reason)
            for _ in range(200):
                if z.mapper.dat_bank and 0x100 <= z.pc < 0xe000:
                    return
                z.step()
            self.fail("idle return never reached the application")

    def syscall(self, z, number, block, code=0x1C00):
        """One RST 30h from the shell's page 0 (the machine is not resumed
        afterwards: the fragment overwrites shell code).  Interrupts
        masked; returns (HL, carry, T-states from the RST to the next
        instruction)."""
        z.wr(code, 0xF7)
        z.wr(code + 1, 0x00)
        z.halted = False
        z.iff1 = z.iff2 = False
        z.pc, z.a, z.hl = code, number, block
        start = z.tstates
        reason, _ = z.run(STEP_LIMIT, stops=StopSet([code + 1]),
                          check_first=False)
        self.check(reason == "stop", bytes(z.sio_tx)[-120:])
        return z.hl, z.f & 1, z.tstates - start

    def put(self, z, addr, data):
        for index, byte in enumerate(data):
            z.wr(addr + index, byte)

    def bind(self, z, path, flags=0, block=0x1D00, text=0x1D80):
        self.put(z, text, path.encode("ascii") + b"\0")
        self.put(z, block, struct.pack("<HHHBB", text, len(path), flags,
                                       0, 0))
        handle, carry, _ = self.syscall(z, SYS_BIND, block)
        self.check(not carry, "bind %s: error %d" % (path, z.a))
        return handle

    def call(self, z, handle, op, buffer=0, length=0, direction=DESC_NONE,
             payload=b"", de=0, hl=0, code=0x1C00, block=0x1D00):
        """One RST 20h channel call from the shell's page 0 (not resumed
        afterwards), interrupts masked.  A `payload` travels as the IN
        buffer at `block`.  Returns (HL, T-states from the RST to the next
        instruction); a structural refusal (carry) fails the check."""
        if payload:
            self.put(z, block, payload)
            buffer, length, direction = block, len(payload), DESC_IN
        z.wr(code, RST20)
        z.wr(code + 1, 0x00)
        z.halted = False
        z.iff1 = z.iff2 = False
        z.pc, z.a, z.b = code, handle, op
        z.de, z.hl = de, hl
        z.ix, z.iy = buffer, buffer_word(length, direction)
        start = z.tstates
        reason, _ = z.run(STEP_LIMIT, stops=StopSet([code + 1]),
                          check_first=False)
        self.check(reason == "stop", bytes(z.sio_tx)[-120:])
        self.check(not z.f & 1, "call: error %d" % z.a)
        status = z.hl
        return (status - 0x10000 if status & 0x8000 else status), \
            z.tstates - start


class ProductionShellReplay(Board, ShellReplay):
    """The production image: booted from reset (the ROM bootstrap
    runs), so the serial-connect delay runs too."""

    STORE = os.path.join(SYSTEM_DIR, "sys", "modules")  # its programs:

    def make_cpu(self, card=False, files=None):
        z = super().make_cpu(card, files)
        self.request_shell(z)
        return z

    def start(self, card=False):
        z = self.make_cpu(card)
        self.run_to(z, CARD_PROMPT if card else NO_CARD_PROMPT)
        return z

    def nucleus(self, addr):
        """A fixed-region address as a physical one."""
        return FIXED_PAGES[(addr >> 13) - 1] * PAGE | (addr & 0x1FFF)

    def prepared_pages(self, context):
        """Return the physical pages from the image's checked link declaration."""
        with open(os.path.join(ROOT, self.subdir, "konaos.checked.json")) as handle:
            return json.load(handle)["contexts"][context]["pages"]

    def linked_object_pages(self, zone):
        """Return the image plan's checked backing for an owned physical extent."""
        with open(os.path.join(ROOT, self.subdir, "placement.json")) as handle:
            return json.load(handle)["zones"][zone]["pages"]

    def free_pages(self, z):
        owner = self.nucleus(self.syms["_kos_page_owner"])
        return sum(1 for byte in z.phys[owner:owner + SRAM_PAGES]
                   if byte == 0)

    def call_fixed(self, z, name, a=0, hl=0, de=0):
        """Run one fixed-region function from a stopped machine, on the
        ISR stack (not resumed afterwards).  Returns DE."""
        z.halted = False
        z.iff1 = z.iff2 = False
        z.sp = STOP + 0x80
        z.push16(STOP)
        z.a, z.hl, z.de = a, hl, de
        z.pc = self.syms[name]
        reason, _ = z.run(STEP_LIMIT, stops=StopSet([STOP]),
                          check_first=False)
        self.check(reason == "stop", "%s did not return" % name)
        return z.de


@require(os.path.isfile(os.path.join(ROOT, SYSTEM_DIR, SYSTEM_IMAGE)),
                     "make builds the image")
class ProductionShellCase(ProductionShellReplay, unittest.TestCase):
    def setUp(self):
        test = getattr(self, self._testMethodName)
        directory = "build-validation" if getattr(test, "validation_store", False) else SYSTEM_DIR
        self.load_image(directory, SYSTEM_IMAGE, SYSTEM_MAP)
        self.STORE = os.path.join(directory, "sys", "modules")


def validation_store(test):
    """Only these replay cases require a displaced ROMFS fixture."""
    test.validation_store = True
    return test


class TestConcurrentLoads(ProductionShellCase):
    """Run real START and WAIT calls through IOC-FAT and its eight FILE slots."""

    def make_source(self):
        from tests.subsys.gen_exe_fixtures import container
        z = self.start(True)
        self.idle(z)
        self.closes = []
        close = z.hid._fs2_close

        def observe_close(seq, data):
            self.closes.append(bytes(data[:2]))
            return close(seq, data)

        z.hid._fs2_close = observe_close
        # LD HL,0106h / XOR A / RST 30h exits with the word at 0106h.
        # More than one 512-byte transfer is required before entry.
        for i in range(9):
            code = b"\x21\x06\x01\xaf\xf7\x76" + struct.pack("<H", 0x5100+i)
            z.hid.fs2_add("L%d.EXE" % i, container(code + bytes(4096)))
        return z

    def admit(self, z, index, error=0):
        path = ("/fs/L%d.EXE" % index).encode("ascii")
        self.put(z, 0x1d80, path)
        self.put(z, 0x1d00, struct.pack("<HH", 0x1d80, len(path)) + bytes(17))
        hl, carry, _ = self.syscall(z, 5, 0x1d00)
        self.assertEqual((hl, carry, z.a), (0, bool(error), error))
        return bytes(z.rd(0x1d00+i) for i in range(5))

    def collect(self, z, token, status, error=0):
        self.put(z, 0x1d00, token + b"\0")
        hl, carry, _ = self.syscall(z, 0x16, 0x1d00)
        self.assertEqual((hl, carry, z.a), (status, bool(error), error))

    def test_eight_file_limit_and_exact_reuse(self):
        z = self.make_source()
        free = self.free_pages(z)
        tokens = [self.admit(z, i) for i in range(8)]
        self.assertEqual(len(set(tokens)), 8)
        self.assertTrue(all(x is not None for x in z.hid.fs2_slots))
        self.admit(z, 8, 0x17)  # EMFILE before any child is published
        for i, token in enumerate(tokens):
            self.collect(z, token, 0x5100+i)
        self.assertEqual((self.free_pages(z), z.hid.fs2_slots), (free, [None]*8))
        self.assertEqual((len(self.closes), len(set(self.closes))), (8, 8))
        self.collect(z, self.admit(z, 8), 0x5108)
        self.assertEqual(len(self.closes), 9)
        self.assertEqual((self.free_pages(z), z.hid.fs2_slots), (free, [None]*8))

    def test_parent_exit_orphans_an_admitted_load(self):
        z = self.make_source()
        token = self.admit(z, 0)
        self.put(z, 0x1d00, struct.pack("<H", 42))
        self.put(z, 0x1c00, b"\xf7\x76")
        z.pc, z.a, z.hl = 0x1c00, 0, 0x1d00
        self.assertEqual(z.run(STEP_LIMIT, StopSet([self.syms["_process_load"]]))[0], "stop")
        table = z.phys[self.nucleus(self.syms["_sr_home"]+2)] * PAGE
        row = table + token[0]*256
        self.assertEqual((z.phys[row+53], z.phys[row+251]), (255, 1))
        # Check release before the launcher is allowed to reuse this slot.
        self.assertEqual(z.run(STEP_LIMIT, StopSet([self.syms["_process_exec"]]))[0], "stop")
        self.assertEqual((z.phys[row+49], len(self.closes)), (0, 1))
        self.run_to(z, CARD_PROMPT, since=len(z.glyphs))
        self.assertIn(b"boot: /system/shell.exe exit 42", bytes(z.sio_tx))
        self.assertEqual(z.hid.fs2_slots, [None]*8)

    def test_late_root_read_error_reports_failure_then_recovers(self):
        z = self.make_cpu()
        for name in ("_process_load", "_kos_ipc_call_pages"):
            self.assertEqual(z.run(STEP_LIMIT, StopSet([self.syms[name]]))[0], "stop")
            self.assertEqual(z.mapper.dat_bank, 0)
        # Fail the first actual payload read after a successful START.
        z.pc, z.de = z.pop16(), 0xfff6
        self.run_to(z, "Z80> ")
        self.assertIn(b"boot: /system/shell.exe failed 37", bytes(z.sio_tx))
        self.type_line(z, "q", NO_CARD_PROMPT)
        self.assertIn(b"boot: /system/monitor.exe exit 0", bytes(z.sio_tx))
        self.assertEqual(bytes(z.sio_tx).count(b"failed 37"), 1)

    def test_media_loss_after_start_consumes_one_awaited_child(self):
        z = self.make_source()
        free = self.free_pages(z)
        token = self.admit(z, 0)
        z.hid.fs2_bump_generation()
        self.collect(z, token, 0, 0x1b)
        self.collect(z, token, 0, 0x15)
        self.assertEqual((self.free_pages(z), z.hid.fs2_slots), (free, [None]*8))
        self.collect(z, self.admit(z, 1), 0x5101)
        self.assertEqual((self.free_pages(z), z.hid.fs2_slots), (free, [None]*8))


class TestBoot(ProductionShellCase):
    def test_boot_lands_on_the_prompt_without_a_card(self):
        z = self.start()
        self.assertEqual(bytes(z.sio_tx), BOOT_SIO)
        trace = self.trace(z)
        self.assertIn(b"drivers: ready\r\n", bytes(z.sio_tx))
        self.assertIn(NO_FILESYSTEM, trace)
        self.assertTrue(trace.endswith(NO_CARD_PROMPT), trace[-80:])
        self.assertNotIn("boot: ", trace)

    def test_boot_lands_on_the_card_root(self):
        z = self.start(card=True)
        trace = self.trace(z)
        self.assertNotIn(NO_FILESYSTEM, trace)
        self.assertTrue(trace.endswith(CARD_PROMPT), trace[-80:])

    def test_history_survives_split_escape_and_parameterized_arrows(self):
        z = self.start()
        self.type_line(z, "echo recalled", NO_CARD_PROMPT)
        for rest in (b"[A", b"[1;5A"):
            self.idle(z)
            z.hid.hid_queue.extend(b"\x1b")
            self.assertIsNotNone(self.drive(z, STEP_LIMIT,
                tick=lambda _: not z.hid.hid_queue))
            self.idle(z)
            at = len(z.glyphs)
            z.hid.hid_queue.extend(rest + b"\r\necho next\r")
            self.run_to(z, "\nnext\n", since=at)
            self.idle(z)
            out = self.trace(z, at)
            self.assertIn("\nrecalled\n/system> echo next\nnext\n/system> ", out)
            self.assertEqual(out.count(NO_CARD_PROMPT), 2)
            self.type_line(z, "echo recalled", NO_CARD_PROMPT)

    def test_built_in_commands(self):
        z = self.start()
        self.assertIn("\n/system\n",
                      self.type_line(z, "pwd", NO_CARD_PROMPT))
        self.assertIn("\nhi\n", self.type_line(z, "echo hi",
                                                NO_CARD_PROMPT))
        listing = self.type_line(z, "ls /system", NO_CARD_PROMPT)
        for name in ("shell.exe", "monitor.exe", "drivers.man"):
            self.assertIn(name, listing)
        self.assertIn("built-ins: cd pwd",
                      self.type_line(z, "help", NO_CARD_PROMPT))


class TestPrograms(ProductionShellCase):
    @validation_store
    def test_a_store_program_returns_its_status(self):
        """fs_child from the store: its arguments, a file it creates on
        the card through the IOC-FAT driver, and its exit status."""
        z = self.start(card=True)
        fresh = self.type_line(z, "fs_child tail-42", CARD_PROMPT)
        self.assertIn('fs-child: tail "tail-42" argc 1', fresh)
        self.assertIn("fs-child: PASS", fresh)
        self.assertIn("[exit 42]", fresh)

    @validation_store
    def test_abi_refusal_precedes_launch_and_preserves_parent(self):
        import exepack
        with open(os.path.join(ROOT, self.STORE, "fs_child.exe"), "rb") as f:
            current = f.read()
        self.assertEqual(current[5], 6)
        z = self.make_cpu(card=True)
        for abi in (3, 4, 5):
            old = current[:5] + bytes([abi]) + current[6:]
            with self.assertRaises(exepack.ExeError):
                exepack.validate_image(old)
            z.hid.fs2_add(f"OLD{abi}.EXE", old)
        z.hid.fs2_add("NEW.EXE", current)
        self.run_to(z, CARD_PROMPT)
        self.idle(z)
        before = self.free_pages(z), tuple(z.mapper.entries[8:])
        for abi in (3, 4, 4, 5, 5):
            at = len(z.glyphs)
            z.hid.hid_queue.extend(f"/OLD{abi}.EXE tail-42\r".encode())
            def reject_launch(_):
                self.fail(f"ABI {abi} reached process launch")
            def at_prompt(_):
                self.pump(z)
                return CARD_PROMPT in self.trace(z, at)
            self.assertIsNotNone(self.drive(z, STEP_LIMIT,
                {self.syms["_kos_process_launch"]}, reject_launch, tick=at_prompt))
            self.assertIn(f"/OLD{abi}.EXE: incompatible EXE ABI", self.trace(z, at))
            self.idle(z)
            self.assertEqual((self.free_pages(z), tuple(z.mapper.entries[8:])), before)
        fresh = self.type_line(z, "/NEW.EXE tail-42", CARD_PROMPT)
        self.assertIn("fs-child: PASS", fresh)
        self.assertIn("[exit 42]", fresh)
        self.idle(z)
        self.assertEqual((self.free_pages(z), tuple(z.mapper.entries[8:])), before)

    def test_exit_reaches_the_launcher_and_the_shell_starts_again(self):
        z = self.start()
        fresh = self.type_line(z, "exit 42", NO_CARD_PROMPT)
        self.assertIn(b"boot: /system/shell.exe exit 42\r\n", bytes(z.sio_tx))
        self.assertTrue(fresh.endswith(NO_CARD_PROMPT), fresh[-40:])

    def test_a_card_program_streams_through_the_driver(self):
        """A copy of the shell on the card runs as the child: its image is
        read through IOC-FAT FILE calls, not from the store's pages."""
        z = self.start(card=True)
        self.type_line(z, "cp /system/shell.exe /fs/S.EXE", CARD_PROMPT)
        fresh = self.type_line(z, "/S.EXE", CARD_PROMPT)
        self.assertIn("KonaOS v1.0.0", fresh)
        fresh = self.type_line(z, "exit 3", CARD_PROMPT)
        self.assertIn("[exit 3]", fresh)

    @validation_store
    def test_the_child_inherits_the_cwd(self):
        z = self.start(card=True)
        self.type_line(z, "cd /system", NO_CARD_PROMPT)
        z.hid.hid_queue.extend(b"fs_child tail-42\r")
        launch = self.syms["_kos_process_launch"]
        self.assertIsNotNone(self.drive(z, STEP_LIMIT, watch={launch},
                                        hook=lambda _step: True))
        pid = z.phys[self.nucleus(self.syms["_process_running_pid"])]
        # Read the child's CWD with the linked VFS CODE and DATA visible.
        page3, page4 = self.prepared_pages("vfs")[3:5]
        self.call_fixed(z, "sr_map_code", de=page3 | (page4 << 8))
        cwd = self.call_fixed(z, "_vfs_cwd_for", a=pid)
        at = SET0_PAGES[(cwd >> 13) - 3] * PAGE | (cwd & 0x1FFF)
        self.assertEqual(bytes(z.phys[at:at + 8]), b"/system\0")

    @validation_store
    def test_page_counts_return_after_ten_runs(self):
        z = self.start()
        self.idle(z)
        before = self.free_pages(z)
        for _ in range(10):
            self.assertIn("[exit 1]",
                          self.type_line(z, "fs_child", NO_CARD_PROMPT))
        self.idle(z)
        self.assertEqual(self.free_pages(z), before)


class TestReboot(ProductionShellCase):
    def test_reboot_returns_to_the_rom_view_and_boots_again(self):
        z = self.start()
        z.hid.hid_queue.extend(b"reboot\r")
        seen = {}

        def reset(_step):
            seen["map_enable"] = z.mapper.map_enable
            seen["resets"] = z.hid.host_resets
            return True

        self.assertIsNotNone(self.drive(z, STEP_LIMIT, watch={0x0000},
                                        hook=reset))
        self.assertEqual(seen, {"map_enable": 0, "resets": 1})
        self.request_shell(z)
        since = len(z.glyphs)
        self.run_to(z, NO_CARD_PROMPT, since=since)
        self.assertEqual(bytes(z.sio_tx), BOOT_SIO + BOOT_SIO)
        self.assertIn("KonaOS v", self.trace(z, since))


class TestIrqTrampoline(ProductionShellCase):
    """The timer forces its prepared mapping even when a foreground write is pending."""

    CTC2_VECTOR = 0x04          # the timer driver's channel (CTC base 00h)
    ENTRY = 3                   # first CODE view mirror/OUT pair

    def test_an_irq_between_mirror_and_out_runs_on_its_prepared_map(self):
        z = self.start()
        self.idle(z)
        out = self.syms["sr_map_code3_out"]
        handler = self.prepared_pages("driver_small")[3:7]
        mirror = 0xEF10 - 0xE000 + 0xFF * PAGE     # KOS_DAT_SYSTEM
        seen = {}

        def lagging(_step):
            if "taken" in seen:
                # The handler's first instruction (the executive and the
                # trampoline run in the fixed region, below 6000h): the
                # The ISR has reached the actual timer callback.
                if 0x5F00 <= z.sp < 0x6000 and z.pc == self.syms["_timer_irq_handler"] & 0xFFFF:
                    seen["entries"] = tuple(z.mapper.entries[3:7])
                    return True
                return None
            if (z.c == self.ENTRY and z.mapper.entries[self.ENTRY] != z.phys[mirror + self.ENTRY] and
                    z.iff1):
                seen["taken"] = z.mapper.entries[self.ENTRY]
                z.assert_int(self.CTC2_VECTOR)
                return set(range(0x6000, 0x10000))
            return None

        since = len(z.glyphs)
        z.hid.hid_queue.extend(b"ls /system\r")
        self.assertIsNotNone(self.drive(z, STEP_LIMIT, watch={out},
                                        hook=lagging),
                             "no driver call found the entry lagging")
        self.assertEqual(seen["entries"], tuple(handler))
        # The interrupted call finished and the shell goes on.
        self.run_to_pattern(z, r"\n/system> $", since=since)
        self.idle(z)
        self.assertIn("\n/system\n", self.type_line(z, "pwd", NO_CARD_PROMPT))


class ProductionCallHarness(ProductionShellCase):
    """Synchronous channel calls (RST 20h) from the shell's page 0
    (interrupts masked unless a test enables them), with the driver's side
    injected: at a driver's handler entry the test calls a nucleus service
    exactly as the driver would (its registers and stack arguments; the
    request token is the handler's IX), then resumes the handler with
    every register as it was."""

    CODE, BLOCK, FRAME, BUFFER = 0x1C00, 0x1D00, 0x1E00, 0x1E80
    SOUND_WRITE = 1             # KSOUND write: register/value pairs in
    EINVAL, EBUSY = -2, -4
    CARD = False

    def prepare(self, z):
        """Shell commands before the first injected syscall (which
        overwrites shell code)."""

    def setUp(self):
        super().setUp()
        self.z = z = self.start(card=self.CARD)
        self.prepare(z)
        self.idle(z)
        self.joy = self.bind(z, "/dev/input/joy/0")
        self.sound = self.bind(z, "/dev/sound")
        self.entries = {}       # dispatch entry -> its endpoint number
        self.actions = []       # one per dispatch entry, in order
        self.dat_writes = []
        self.moves = collections.Counter()
        self.watch = None
        self.before = self.mapping()

    def mapping(self):
        z = self.z
        mirror = bytes(z.rd(0xEF10 + i) for i in range(16))  # KOS_DAT_*
        return tuple(z.mapper.entries), z.mapper.dat_bank, mirror

    def assert_exact(self, before=None):
        entries, bank, mirror = self.mapping()
        self.assertEqual((entries, bank, mirror), self.before if before is None else before)
        self.assertEqual(bytes(entries), mirror)

    def assert_user_return(self, before=None):
        # A dispatched call may leave its last provider resident in system
        # slots 3-6. Everything else, including all working slots, is exact.
        entries, bank, mirror = self.mapping()
        prior, prior_bank, _ = self.before if before is None else before
        self.assertEqual((entries[:3], entries[7:], bank),
                         (prior[:3], prior[7:], prior_bank))
        self.assertEqual(bytes(entries), mirror)

    def step(self, until):
        """Run to `until` (a predicate), firing the injected actions at
        dispatch entries, counting DAT entry writes and the bytes block
        moves carry from one physical page to another (`moves`), and
        calling `watch` before every instruction."""
        z = self.z
        handlers = {endpoint["dispatch"]
                    for driver in self.checked_link["drivers"].values()
                    for endpoint in driver["endpoints"]}
        last = None
        for _ in range(STEP_LIMIT):
            if until(z):
                return
            # A handler entry (system bank), once per arrival: an
            # interrupt taken there returns to the same PC.
            if z.pc in handlers and z.mapper.dat_bank == 0 and \
                    last != z.pc and self.actions:
                last = z.pc
                self.actions.pop(0)(z)
                continue
            last = z.pc
            if self.watch is not None:
                self.watch(z)
            op, ext = z.rd(z.pc), z.rd(z.pc + 1)
            if op == 0xED and ext & 0xC7 == 0x41 and z.c <= 15 and not z.b & 0x80:
                registers = (z.b, z.c, z.d, z.e, z.h, z.l, 0, z.a)
                self.dat_writes.append((z.c, registers[(ext >> 3) & 7]))
            elif op == 0xD3 and ext <= 15 and not z.a & 0x80:
                self.dat_writes.append((ext, z.a))
            if op == 0xED and ext in (0xA0, 0xA8, 0xB0, 0xB8):
                pages = (z.mapper.physical(z.hl) >> 13,
                         z.mapper.physical(z.de) >> 13)
                bc = z.bc
                z.step()
                self.moves[pages] += (bc - z.bc) & 0xFFFF
                continue
            z.step()
        self.fail("no return (PC=%04X)" % z.pc)

    def raw_call(self, handle, op, buffer=0, length=0,
                 direction=DESC_NONE, payload=b"", enabled=False, de=0,
                 hl=0, word=None):
        """One RST 20h channel call; returns (HL, carry).  A `payload`
        travels as a 5..24-byte IN buffer at BLOCK; `word` overrides the
        buffer word built from length and direction.  On carry A is the
        errno."""
        z = self.z
        if payload:
            self.put(z, self.BLOCK, payload)
            buffer, length, direction = self.BLOCK, len(payload), DESC_IN
        self.put(z, self.CODE, bytes([RST20, 0]))
        z.halted = False
        z.iff1 = z.iff2 = enabled
        z.pc, z.a, z.b = self.CODE, handle, op
        z.de, z.hl = de, hl
        z.ix = buffer
        z.iy = buffer_word(length, direction) if word is None else word
        self.step(lambda m: m.pc == self.CODE + 1)
        status = z.hl - 0x10000 if z.hl & 0x8000 else z.hl
        return status, z.f & 1

    def inject(self, name, a=0, l=0, de=0, hl=None, stack=(), bc=None, iy=None):
        """Call a driver_api entry from the dispatch entry the machine is
        stopped at (`stack`: words, or the exact bytes); returns its DE
        with every register put back."""
        z = self.z
        names = ("a", "f", "b", "c", "d", "e", "h", "l", "ix", "iy", "sp")
        saved = {n: getattr(z, n) for n in names}
        resume = z.pc
        if isinstance(stack, bytes):
            z.sp = (z.sp - len(stack)) & 0xFFFF
            self.put(z, z.sp, stack)
        else:
            for word in reversed(stack):
                z.push16(word)
        z.push16(resume)
        z.a, z.l, z.de = a, l, de
        if hl is not None:
            z.hl = hl
        if bc is not None:
            z.bc = bc
        if iy is not None:
            z.iy = iy
        z.pc = self.syms[name]
        self.step(lambda m: m.pc == resume and m.sp == saved["sp"])
        result = z.de
        for n, value in saved.items():
            setattr(z, n, value)
        return result - 0x10000 if result & 0x8000 else result

    def stdout(self):
        """The shell's standard output channel (its startup block)."""
        return self.z.rd(0x00FE)

    def sound_payload(self):
        self.put(self.z, self.BUFFER, bytes([4, 0x7F]) * 16)


class TestIpcCalls(ProductionCallHarness):
    """Every channel call leaves the caller's exact mapping (hardware and
    mirrors) and no request a later call could name: a buffer call, a
    null call, a refused handle and refused buffers; an NMI inside a CODE
    entry's write (architecture 2.7.6, DESIGN \u00a71.2)."""

    def test_buffer_null_and_refused_calls_leave_no_state(self):
        z = self.z
        self.sound_payload()
        self.assertEqual(self.raw_call(self.sound, self.SOUND_WRITE,
                                       self.BUFFER, 32, DESC_IN), (32, 0))
        self.assert_user_return()
        # The previous call's request is not the null call's: the
        # joystick request names no buffer, so a copy its handler attempts
        # through the token (the slot the sound call used) is refused.
        stale = []

        def copy(_z):
            token = z.ix
            stale.append(self.inject("_kos_copy_in", hl=token, de=0,
                                     stack=(0x6000, 1)))

        self.actions = [copy]
        self.assertEqual(self.raw_call(self.joy, KJOY_OP_READ), (0, 0))
        self.assertEqual(stale, [self.EINVAL])
        self.assert_user_return()
        # A handle nobody bound: a structural refusal, carry set, A = errno.
        before_refusal = self.mapping()
        _status, carry = self.raw_call(0x7E, KJOY_OP_READ)
        self.assertEqual((carry, z.a), (1, -self.EINVAL))
        self.assert_exact(before_refusal)
        # Buffers outside 0100h-DFFFh, a length beyond 4096, a zero
        # length with a direction and the forward bit (a user may not
        # forward): structural refusals, nothing reaches the driver.
        for buffer, word in ((0x0080, buffer_word(32, DESC_IN)),
                             (0xDFF0, buffer_word(32, DESC_IN)),
                             (self.BUFFER, buffer_word(4097, DESC_IN)),
                             (self.BUFFER, 1 << 14),
                             (self.BUFFER, buffer_word(32, DESC_IN) |
                              0x2000)):
            self.actions = [lambda _z: self.fail("dispatched")]
            _status, carry = self.raw_call(self.sound, self.SOUND_WRITE,
                                           buffer, word=word)
            self.actions = []
            self.assertEqual((carry, z.a), (1, -self.EINVAL),
                             (hex(buffer), hex(word)))
            self.assert_exact(before_refusal)
        self.assertEqual(self.raw_call(self.joy, KJOY_OP_READ), (0, 0))
        self.assert_user_return()

    def test_copy_threshold_in_both_directions_and_across_a_page(self):
        z = self.z
        # Reserved part of the 512-byte driver stack, well below the
        # active SP at the endpoint. Working addresses use separate pages.
        scratch = 0x5D20
        before = self.mapping()
        for address in (self.BUFFER, 0x7FE0):
            for length in (63, 64, 65):
                with self.subTest(address=hex(address), length=length):
                    incoming = bytes(range(length))
                    outgoing = incoming[::-1]
                    self.put(z, address - 1, b"\xa5" + incoming + b"\x5a")
                    check = self.mapping()

                    def transfer(m):
                        token = m.ix
                        self.assertEqual(self.inject("_kos_copy_in", hl=token,
                                                     stack=(scratch, length)),
                                         length)
                        self.assertEqual(bytes(m.rd(scratch + i) for i in range(length)),
                                         incoming)
                        self.put(m, scratch, outgoing)
                        self.assertEqual(self.inject("_kos_copy_out", hl=token,
                                                     stack=(scratch, length)),
                                         length)
                        self.assertTrue(m.iff1 and m.iff2)

                    self.actions = [transfer]
                    self.assertEqual(self.raw_call(self.joy, KJOY_OP_READ,
                                                   address, length, 3,
                                                   enabled=True), (0, 0))
                    self.assertFalse(self.actions)
                    self.assertEqual(bytes(z.rd(address - 1 + i)
                                           for i in range(length + 2)),
                                     b"\xa5" + outgoing + b"\x5a")
                    self.assertTrue(z.iff1 and z.iff2)
                    self.assert_user_return(check)
        self.assert_user_return(before)

    def test_video_refuses_retired_operations_without_drawing(self):
        z = self.z
        video = self.bind(z, "/dev/video")
        before = self.mapping()
        generation = self.raw_call(video, KVIDEO_OP_EPOCH)
        self.assertEqual(generation[1], 0)
        self.assertGreaterEqual(generation[0], 0)
        screen = bytes(z.vdp.vram)
        for op in (1, 2, 4, 5, 7):
            self.assertEqual(self.raw_call(video, op), (self.EINVAL, 0))
            self.assert_user_return(before)
        self.assertEqual(self.raw_call(video, KVIDEO_OP_EPOCH), generation)
        self.assertEqual(bytes(z.vdp.vram), screen)
        self.assertEqual(self.raw_call(self.joy, KJOY_OP_READ), (0, 0))

    def test_an_nmi_inside_a_code_mapping_write(self):
        """An NMI taken between a CODE entry's mirror write and its OUT
        (the routed vector is idle): the call ends in the caller's exact
        mapping."""
        z = self.z
        out = self.syms["sr_map_code3_out"]
        taken = []
        count = z.nmi_count

        def lagging(m):
            if (not taken and m.pc == out and
                    m.mapper.physical(m.pc) == self.nucleus(out) and
                    m.mapper.entries[3] != m.rd(0xEF13)):
                taken.append(m.c)
                m.nmi_pending = True
            return False

        self.put(z, self.CODE, bytes([RST20, 0]))
        z.halted = False
        z.iff1 = z.iff2 = False
        z.pc, z.a, z.b = self.CODE, self.joy, KJOY_OP_READ
        z.de, z.hl, z.ix, z.iy = 0, 0, 0, 0
        self.step(lambda m: lagging(m) or m.pc == self.CODE + 1)
        self.assertEqual(taken, [3])
        self.assertEqual(z.nmi_count, count + 1)
        self.assertEqual((z.hl, z.f & 1), (0, 0))
        self.assert_user_return()


class TestRomfsPhysicalRead(ProductionCallHarness):
    """Read captured pages through the ordinary bound ROMFS channel."""

    def shell_file(self):
        with open(os.path.join(self.STORE, "shell.exe"), "rb") as image:
            return image.read()

    def read_memory(self, address, length):
        return bytes(self.z.rd(address + index) for index in range(length))

    def test_equal_mouse_tags_do_not_transfer_the_global_claim(self):
        # Run real control and unbind syscalls on both process mappings.
        # Nonowner OFF, close and exit must preserve the exact owner.
        for retirement in ("close", "exit", "owner-exit"):
            with self.subTest(retirement=retirement):
                z = self.start(card=True)
                self.idle(z)
                z.ioc_peer.level = 77
                z.ioc_peer.mouse_mount()
                block, text = 0x1d00, 0x1d80
                mouse = self.bind(z, "/dev/input/mouse")
                def control(operation, error=0):
                    pid = self.nucleus_bytes(z, self.syms["_process_running_pid"], 1)[0]
                    self.put(z, block, bytes(4) + bytes([mouse, operation, 0, 0]))
                    value, carry, _ = self.syscall(z, SYS_BIND, block, code=self.CODE + 16*pid)
                    self.assertEqual(self.nucleus_bytes(z, self.syms["_process_running_pid"], 1)[0], pid)
                    self.assertEqual((carry, z.a if carry else value), (int(bool(error)), error))
                def claim(pid):
                    self.assertEqual(self.nucleus_bytes(z, self.syms["_input_mouse_owner"], 1)[0],
                                     pid + 1)
                    self.assertEqual(self.nucleus_bytes(z, self.syms["_input_mouse_tag"], 1)[0],
                                     mouse if pid >= 0 else 0)
                if retirement != "owner-exit":
                    control(0x6b)
                    claim(0)
                path = b"/system/shell.exe"
                self.put(z, text, path + b"\0")
                self.put(z, block, struct.pack("<HHHHBBBH", text, len(path), 0, 0, 16, 0, 0, 0))
                self.assertEqual(self.syscall(z, 5, block)[1], 0)
                self.put(z, block, bytes(5) + b"\6")
                # A claim may reschedule the parent while the detached
                # service runs. Its next instruction repeats WAIT_YIELD.
                self.put(z, self.CODE + 1, bytes([0x21, 0, 0x1d, 0x3e, 0x16,
                                                0xc3, self.CODE & 255, self.CODE >> 8]))
                z.pc, z.a, z.hl = self.CODE, 0x16, block
                self.assertEqual(z.run(STEP_LIMIT, StopSet([self.syms["_kos_process_launch"]]))[0],
                                 "stop")
                for _ in range(500):
                    if z.mapper.dat_bank and 0x100 <= z.pc < 0xe000:
                        break
                    z.step()
                self.assertEqual(self.nucleus_bytes(z, self.syms["_process_running_pid"], 1), b"\1")
                for _ in range(mouse & 31):
                    self.bind(z, "/system/shell.exe", KFS_O_READ)
                self.assertEqual(self.bind(z, "/dev/input/mouse"), mouse)
                if retirement == "owner-exit":
                    control(0x6b)
                    claim(1)
                else:
                    control(0x6b, 4)
                    control(0x6c, 2)
                    claim(0)
                    if retirement == "close":
                        self.put(z, block, bytes([mouse]))
                        self.assertEqual(self.syscall(z, 8, block)[1], 0)
                        claim(0)
                self.put(z, block, bytes(2))
                z.wr(self.CODE, 0xf7)
                z.pc, z.a, z.hl = self.CODE, 0, block
                self.assertEqual(z.run(STEP_LIMIT, StopSet([self.CODE+1]))[0], "stop")
                self.assertEqual(self.nucleus_bytes(z, self.syms["_process_running_pid"], 1), b"\0")
                if retirement == "owner-exit":
                    claim(-1)
                    control(0x6b)
                claim(0)
                control(0x6c)
                claim(-1)

    def test_romfs_input_loan(self):
        z = self.z
        path = b"/system/shell.exe"
        handle = self.bind(z, path.decode(), KFS_O_READ)
        block, text = 0x1d00, 0x1d80
        self.put(z, text, path + b"\0")
        row = self.process_address(z, 0, 156 + (handle & 31) * 4)
        def owner():
            return z.phys[row + 1]
        def launch(output, stdin):
            self.put(z, block, struct.pack("<HHHHBBBH", text, len(path), 0, 0,
                                           16, output, stdin, 0))
            return self.syscall(z, 5, block)[1]
        self.assertEqual(owner(), 0)
        self.assertEqual(launch(handle, 0), 1)
        self.assertEqual(z.a, 2)
        self.assertEqual(owner(), 0)
        self.assertEqual(launch(0, handle), 0)
        self.assertEqual(owner(), 64 + z.rd(block))
        self.assertEqual(z.rd(block), 1)
        # Yield from the lender and intercept the borrower at its own
        # entry. Both RSTs use the same permanent virtual address but
        # their physical pages and channel namespaces differ.
        self.put(z, block, bytes(5) + b"\6")
        z.pc, z.a, z.hl = self.CODE, 0x16, block
        self.assertEqual(z.run(STEP_LIMIT, StopSet([self.syms["_kos_process_launch"]]))[0],
                         "stop")
        for _ in range(500):
            if z.mapper.dat_bank and 0x100 <= z.pc < 0xe000:
                break
            z.step()
        self.assertEqual(self.nucleus_bytes(z, self.syms["_process_running_pid"], 1)[0], 1)
        self.assertEqual(z.rd(0xfe), 0)
        copy = z.rd(0xff)
        self.assertTrue(copy)
        self.assertEqual(self.live_channels(z)[1, copy & 31][:2], bytes([copy, 1]))
        self.assertEqual(self.call(z, copy, KFILE_OP_READ, text, 4, DESC_OUT)[0], 4)
        self.assertEqual(self.read_memory(text, 4), self.shell_file()[:4])
        self.put(z, block, bytes(2))
        z.wr(self.CODE, 0xf7)
        z.pc, z.a, z.hl = self.CODE, 0, block
        self.assertEqual(z.run(STEP_LIMIT, StopSet([self.CODE+1]))[0], "stop")
        self.assertEqual(owner(), 0)
        self.assertEqual(self.call(z, handle, KFILE_OP_READ, text, 4, DESC_OUT)[0], 4)
        self.assertEqual(self.read_memory(text, 4), self.shell_file()[4:8])

    def test_refusals_then_crossing_eof_and_following_reads(self):
        z = self.z
        data = self.shell_file()
        handle = self.bind(z, "/system/shell.exe", KFS_O_READ)
        address, count = 0x7FF0, 64
        sentinel = bytes([0xA5]) * count
        self.put(z, address, sentinel)
        entry = self.syms["_romfs_endpoint_entry"] & 0xFFFF
        loader = self.prepared_pages("loader")
        physical_entry = loader[entry >> 13] * PAGE + (entry & (PAGE - 1))
        irq_at = self.nucleus(self.syms["_ipc_irq_active"])

        self.assertEqual(self.raw_call(handle, KFILE_OP_READ, address, count,
                                       DESC_IN), (self.EINVAL, 0))
        self.assertEqual(self.read_memory(address, count), sentinel)

        def reject_at_entry(override, errno):
            seen = []
            before_call = self.mapping()

            def watch(m):
                if not seen and m.pc == entry and m.mapper.dat_bank == 0 and \
                        m.mapper.physical(m.pc) == physical_entry:
                    seen.append(m.ix)
                    override(m)

            self.watch = watch
            try:
                self.assertEqual(self.raw_call(handle, KFILE_OP_READ, address,
                                               count, DESC_OUT), (errno, 0))
            finally:
                self.watch = None
                z.phys[irq_at] = 0
            self.assertEqual(len(seen), 1)
            self.assertEqual(self.read_memory(address, count), sentinel)
            self.assert_user_return(before_call)

        reject_at_entry(lambda m: setattr(m, "ix", m.ix | 0xE000), self.EINVAL)
        reject_at_entry(lambda m: setattr(m, "iy", buffer_word(count + 1,
                                                              DESC_OUT)),
                        self.EINVAL)
        reject_at_entry(lambda m: m.phys.__setitem__(irq_at, 1), self.EBUSY)

        before_call = self.mapping()
        self.assertEqual(self.raw_call(handle, KFILE_OP_READ, address, count,
                                       DESC_OUT, enabled=True), (count, 0))
        self.assertEqual(self.read_memory(address, count), data[:count])
        self.assertTrue(z.iff1 and z.iff2)
        self.assert_user_return(before_call)
        self.assertEqual(self.raw_call(handle, KFILE_OP_READ, address, count,
                                       DESC_OUT), (count, 0))
        self.assertEqual(self.read_memory(address, count), data[count:2 * count])
        self.assertFalse(z.iff1 or z.iff2)

        payload = struct.pack("<Bi", 0, len(data) - 21)
        self.assertEqual(self.raw_call(handle, KFILE_OP_SEEK, payload=payload),
                         (0, 0))
        self.put(z, address, sentinel)
        self.assertEqual(self.raw_call(handle, KFILE_OP_READ, address, count,
                                       DESC_OUT), (21, 0))
        self.assertEqual(self.read_memory(address, count), data[-21:] + sentinel[21:])
        self.assertEqual(self.raw_call(handle, KFILE_OP_READ, address, count,
                                       DESC_OUT), (0, 0))
        self.assert_user_return(before_call)

    @validation_store
    def test_a_read_crosses_two_active_view_pages(self):
        from tools.exepack import LOAD_BASE, parse_header

        z = self.z
        path = b"/system/xmem_selftest.exe"
        with open(os.path.join(self.STORE, "xmem_selftest.exe"), "rb") as exe:
            entry = LOAD_BASE + parse_header(exe.read())["entry_offset"]
        text = self.BLOCK + 0x80
        self.put(z, text, path + b"\0")
        self.put(z, self.BLOCK, struct.pack("<HHHH", text, len(path), 0, 0) + bytes([8]) + bytes(10))
        self.put(z, self.CODE, b"\xf7\0")
        z.halted = False
        z.iff1 = z.iff2 = False
        z.pc, z.a, z.hl = self.CODE, 0x05, self.BLOCK  # START
        self.assertEqual(z.run(STEP_LIMIT, StopSet([self.CODE + 1]))[0], "stop")
        self.assertFalse(z.f & 1)
        z.pc, z.a, z.hl = self.CODE, 0x16, self.BLOCK  # WAIT
        reason, _ = z.run(STEP_LIMIT, stops=StopSet([entry, self.CODE + 1]),
                          check_first=False)
        self.assertEqual((reason, z.pc, z.mapper.dat_bank), ("stop", entry, 1))

        handle = self.bind(z, "/system/shell.exe", KFS_O_READ)
        self.put(z, self.BLOCK, struct.pack("<HH", 2 * PAGE, 0))
        object_id, carry, _ = self.syscall(z, 0x20, self.BLOCK)  # XMEM_ALLOC
        self.assertFalse(carry)
        self.put(z, self.BLOCK, struct.pack("<HHBBHHH", object_id, 0, 0,
                                            1, 2 * PAGE, 0, 0))
        view, carry, _ = self.syscall(z, 0x2E, self.BLOCK)  # VIEW_PREPARE
        self.assertFalse(carry)
        base, span = struct.unpack("<HH", self.read_memory(self.BLOCK + 8, 4))
        self.assertEqual((base, span), (0xA000, 2 * PAGE))
        home_pages = tuple(z.mapper.entries[13:15])

        def view_op(op):
            self.put(z, self.CODE, b"\xef\0")
            z.pc, z.hl = self.CODE, (op << 8) | view
            self.step(lambda m: m.pc == self.CODE + 1)
            self.assertEqual((z.hl, z.f & 1), (0, 0))

        view_op(1)
        self.assertNotEqual(tuple(z.mapper.entries[13:15]), home_pages)
        before_call = self.mapping()
        address, count = base + PAGE - 16, 64
        data = self.shell_file()
        self.assertEqual(self.raw_call(handle, KFILE_OP_READ, address, count,
                                       DESC_OUT), (count, 0))
        self.assertEqual(self.read_memory(address, count), data[:count])
        self.assert_user_return(before_call)
        view_op(2)
        self.assertEqual(tuple(z.mapper.entries[13:15]), home_pages)
        before_call = self.mapping()
        self.assertEqual(self.raw_call(handle, KFILE_OP_READ, self.BUFFER,
                                       count, DESC_OUT), (count, 0))
        self.assertEqual(self.read_memory(self.BUFFER, count), data[count:2 * count])
        self.assert_user_return(before_call)


class TestPresentationOwnership(ProductionShellCase):
    def test_rendering_uses_no_private_driver_stack_or_font_mapping(self):
        z = self.start()
        self.idle(z)
        mapping = tuple(z.mapper.entries[8:])
        self.assertNotIn("driver_ui_font", self.checked_link["contexts"])
        for symbol in ("_api_bulk_map", "_ipc_bulk_unmap", "_v9958_alt_stack",
                       "_kos_system_page_zero_swap", "_v9958_alt_stack_top"):
            self.assertNotIn(symbol, self.syms)
        self.assertIn("\nsdk cells\n", self.type_line(z, "echo sdk cells", NO_CARD_PROMPT))
        self.idle(z)
        self.assertEqual(tuple(z.mapper.entries[8:]), mapping)


class FileCallHarness(ProductionCallHarness):
    """File reads on the card from the shell's page 0 (ProductionCallHarness),
    each followed by the caller's mapping check."""

    CARD = True
    SYS_CLOSE = 0x08
    FS2_READ = 0x36             # the card read command the peer counts

    def open_ro(self, path):
        return self.bind(self.z, path, KFS_O_READ)

    def close(self, handle):
        self.put(self.z, self.BLOCK, bytes([handle]))
        _status, carry, _ = self.syscall(self.z, self.SYS_CLOSE, self.BLOCK)
        self.assertEqual(carry, 0)

    def seek(self, handle, offset):
        self.assertEqual(self.raw_call(
            handle, KFILE_OP_SEEK,
            payload=b"\0" + offset.to_bytes(4, "little")), (0, 0))

    def card_reads(self):
        return self.z.hid.fs2_counts[self.FS2_READ]

    def read(self, handle, offset, buffer, length):
        """Seek and read; returns (status, card reads, block moves of 16
        bytes or more), with the caller's mapping checked after both calls."""
        # Handle opens can settle the kernel's copy windows before a read.
        before = self.mapping()
        self.seek(handle, offset)
        self.assert_user_return(before)
        reads = self.card_reads()
        self.moves.clear()
        before = self.mapping()
        status, carry = self.raw_call(handle, KFILE_OP_READ, buffer,
                                      length, DESC_OUT)
        self.assertEqual(carry, 0)
        self.assert_user_return(before)
        moves = {k: v for k, v in self.moves.items() if v >= 16}
        return status, self.card_reads() - reads, moves

    def caller_pages(self, buffer, length):
        image = self.z.mapper.entries[8:16]     # the working entries
        return {image[a >> 13] for a in (buffer, buffer + length - 1)}

    def bytes_at(self, buffer, length):
        return bytes(self.z.rd(buffer + i) for i in range(length))


class TestForwardedIocReads(FileCallHarness):
    """Uncached FILE reads through a forwarded OUT token and the IOC lane."""

    DATA = bytes((i * 37 + (i >> 8)) & 255 for i in range(65536))
    EIO, ESTALE = -10, -21
    COUNT, OFFSET = 512, 512
    PREFIX, SUFFIX = bytes(range(0xA0, 0xB0)), bytes(range(0x50, 0x60))

    def prepare(self, z):
        z.hid.fs2_add("LARGE.BIN", self.DATA)

    def setUp(self):
        super().setUp()
        self.handle = self.open_ro("/fs/LARGE.BIN")
        self.stores = []
        self.watch = self.record_receive_store

    def record_receive_store(self, m):
        if m.rd(m.pc) == 0xED and m.rd(m.pc + 1) == 0xA2 and m.c == 0x30:
            self.stores.append(m.mapper.physical(m.hl))

    def guard(self, address):
        self.put(self.z, address - len(self.PREFIX),
                 self.PREFIX + b"\xc3" * self.COUNT + self.SUFFIX)

    def checked_read(self, address, status, enabled=False):
        z = self.z
        before = self.mapping()
        sp = z.sp
        self.moves.clear()
        self.stores.clear()
        self.assertEqual(self.raw_call(self.handle, KFILE_OP_READ, address,
                                       self.COUNT, DESC_OUT, enabled=enabled),
                         (status, 0))
        self.assertEqual(z.sp, sp)
        self.assertEqual((bool(z.iff1), bool(z.iff2)), (enabled, enabled))
        self.assert_user_return(before)
        self.assertEqual(self.bytes_at(address - len(self.PREFIX), len(self.PREFIX)),
                         self.PREFIX)
        self.assertEqual(self.bytes_at(address + self.COUNT, len(self.SUFFIX)),
                         self.SUFFIX)

    def assert_payload(self, address):
        self.assertEqual(self.bytes_at(address, self.COUNT),
                         self.DATA[self.OFFSET:self.OFFSET + self.COUNT])

    def test_bad_ready_leaves_every_byte_and_the_cursor_intact(self):
        z = self.z
        cases = (("offset", 0xA020), ("ready_len", 0xA020), ("ready_len", 0x9F00))
        for fault, address in cases:
            with self.subTest(fault=fault, address=hex(address)):
                self.guard(address)
                self.seek(self.handle, self.OFFSET)
                z.hid.fs2_read_fault = fault
                reads = self.card_reads()
                self.checked_read(address, self.EIO)
                self.assertEqual(self.card_reads() - reads, 2)
                self.assertEqual(self.stores, [])
                self.assertEqual(self.bytes_at(address, self.COUNT),
                                 b"\xc3" * self.COUNT)

                z.hid.fs2_read_fault = None
                syncs = sum(request[0] == z.hid.CMD_LINK_SYNC for request in z.hid.requests)
                self.checked_read(address, self.COUNT)
                # An offset echo arms the peer and is rejected after READY
                # admission. An over-capacity READY is rejected before
                # admission, and the fixture has armed no transfer.
                expected_syncs = syncs + (fault == "offset")
                self.assertEqual(sum(request[0] == z.hid.CMD_LINK_SYNC
                                     for request in z.hid.requests), expected_syncs)
                self.assert_payload(address)
                caller = self.caller_pages(address, self.COUNT)
                if address == 0x9F00:
                    # A clipped loan cannot receive this block. The IOC
                    # writes the staging page and the token copy spans the
                    # two physical caller pages.
                    self.assertEqual(len(caller), 2)
                    self.assertTrue(self.stores)
                    self.assertTrue(all(at >> 13 not in caller for at in self.stores))
                    self.assertEqual(sum(count for (_, dst), count in self.moves.items()
                                         if dst in caller), self.COUNT)
                else:
                    at = z.mapper.physical(address)
                    self.assertEqual(self.stores, list(range(at - 5, at + self.COUNT)))

    def test_post_store_transport_failure_restores_guards_and_cursor(self):
        z = self.z
        address = 0xA020
        for fault in ("header_seq", "header_status", "stall"):
            for enabled in (False, True):
                with self.subTest(fault=fault, enabled=enabled):
                    self.guard(address)
                    self.seek(self.handle, self.OFFSET)
                    z.hid.read_fault = fault
                    reads = self.card_reads()
                    self.checked_read(address, self.EIO, enabled)
                    self.assertEqual(self.card_reads() - reads, 2)
                    target = z.mapper.physical(address)
                    self.assertIn(target - 5, self.stores)
                    self.assertIn(target, self.stores)
                    z.hid.read_fault = None
                    self.checked_read(address, self.COUNT, enabled)
                    self.assert_payload(address)

    def test_stale_media_is_refused_before_writing(self):
        z = self.z
        address = 0xA020
        self.guard(address)
        self.seek(self.handle, self.OFFSET)
        z.hid.fs2_read_fault = "stale"
        self.checked_read(address, self.ESTALE)
        self.assertEqual(self.stores, [])
        self.assertEqual(self.bytes_at(address, self.COUNT), b"\xc3" * self.COUNT)
        z.hid.fs2_read_fault = None
        self.checked_read(address, self.COUNT)
        self.assert_payload(address)

    def test_rt_nmi_and_pending_irq_during_forwarded_streaming(self):
        from pathlib import Path

        from tools.exepack import LOAD_BASE, parse_header
        from z80sim import read_symbols

        z = self.z
        address = 0xA020
        self.guard(address)
        self.seek(self.handle, self.OFFSET)
        physical = z.mapper.physical(address)
        # Use the common-region RT handler from the linked outcome
        # executable. It counts NMIs without changing either map.
        path = Path(ROOT, "build/sys/user/rt.exe")
        data = path.read_bytes()
        symbols = read_symbols(path.parent / "rt/rt.map")
        payload = parse_header(data)["primary_payload_offset"]
        handler_first = payload + symbols["_rt_handler_image"] - LOAD_BASE
        handler_end = payload + symbols["_rt_handler_image_end"] - LOAD_BASE
        self.assertGreater(handler_end, handler_first)
        self.put(z, 0xFC10, data[handler_first:handler_end])
        self.put(z, 0xF100, b"\0\0")
        vector = self.bytes_at(0xEF08, 3)
        self.put(z, 0xEF08, b"\xc3\x10\xfc")

        stub = self.syms["irq_ctc2_stub"]
        counts = {}
        nmis, overruns = z.nmi_count, z.hid.a_overruns
        reads = self.card_reads()

        def interrupt(m):
            self.record_receive_store(m)
            if not counts and self.stores and self.stores[-1] == physical + 300:
                self.assertEqual(m.phys[physical + 299], self.DATA[self.OFFSET + 299])
                self.assertFalse(m.iff1)
                counts["sp"] = m.sp
                counts["bank"] = m.mapper.dat_bank
                counts["map"] = tuple(m.mapper.entries)
                counts["resume"] = m.pc
                m.nmi_pending = True
                m.assert_int(TestIrqTrampoline.CTC2_VECTOR)
            if (counts and "returned" not in counts and m.nmi_count == nmis + 1
                    and m.pc == counts["resume"] and m.sp == counts["sp"]):
                self.assertEqual((m.mapper.dat_bank, tuple(m.mapper.entries)),
                                 (counts["bank"], counts["map"]))
                self.assertFalse(m.iff1)
                counts["returned"] = True
            if counts and m.pc == stub and m.mapper.physical(stub) == self.nucleus_address(stub):
                counts["serviced"] = len(set(self.stores))

        self.watch = interrupt
        try:
            self.checked_read(address, self.COUNT, enabled=True)
        finally:
            self.watch = None
            self.put(z, 0xEF08, vector)
        self.assertTrue(counts.get("returned"), counts)
        self.assertEqual(counts.get("serviced"), self.COUNT + 5)
        self.assertFalse(z.int_pending)
        self.assertEqual(z.nmi_count, nmis + 1)
        self.assertEqual(z.rd16(0xF100), 1)
        self.assertEqual(z.hid.a_overruns, overruns)
        self.assertEqual(self.card_reads() - reads, 1)
        self.assertEqual(set(self.stores), set(range(physical - 5, physical + self.COUNT)))
        self.assert_payload(address)


class TestCacheDelivery(FileCallHarness):
    """A file block the IOC-FAT cache holds reaches the caller in one
    nucleus copy from the cache's page to the caller's (bulk_copy_out),
    wherever the caller buffer lies; the ring and the cache stay
    coherent around it.  M.EXE (with a partial final block) fits
    the cache; S.EXE does not, so a read of it refills the ring with an
    uncached block, which leaves M's blocks to the cache alone."""

    KFILE_OP_WRITE, KFILE_OP_TRUNCATE = 1, 6
    PATH_RECORDS = 32 * 512     # IOCFAT_CACHE_PATHS_AT
    EXTENT = 32 * 512 + 8 * 128
    WANT = None

    def prepare(self, z):
        # Keep a partial last block within the two 4096-byte read windows.
        with open(os.path.join(ROOT, self.STORE, "monitor.exe"), "rb") as source:
            self.want = source.read(6141)
        z.hid.fs2_add("M.EXE", self.want)
        self.type_line(z, "cp /system/shell.exe /fs/S.EXE", CARD_PROMPT)

    def setUp(self):
        super().setUp()
        self.size = len(self.want)
        self.assertGreater(self.size, 4096)
        self.assertLess(self.size, self.PATH_RECORDS - 512)
        self.assertNotEqual(self.size % 512, 0)
        self.cache_pages = set(self.linked_object_pages("driver_cache"))
        self.ring_page = self.prepared_pages("driver_file")[5]
        self.m = self.open_ro("/fs/M.EXE")
        self.s = self.open_ro("/fs/S.EXE")
        self.populate()
        # Cache tests start with both handles and their copy windows ready.
        self.before = self.mapping()

    def populate(self):
        """Every block of M through the cache, then the ring on S."""
        self.assertEqual(self.read(self.m, 0, 0x2000, 4096)[0], 4096)
        self.assertEqual(self.read(self.m, 4096, 0x2000, self.size - 4096)[0],
                         self.size - 4096)
        self.assertEqual(self.read(self.s, 0, 0x2000, 512)[0], 512)

    def test_a_cache_hit_moves_each_payload_byte_once(self):
        """Page 0, across the page 0-1 edge and high across the 5-6 edge:
        512 bytes, one pass from the cache's page to the caller's, no card
        command, the bytes around the buffer untouched; the cached copy
        serves every repeat."""
        for buffer in (0x1000, 0x1F00, 0xBF00):
            self.put(self.z, buffer - 16, b"\xA5" * 16)
            self.put(self.z, buffer + 512, b"\x5A" * 16)
            status, reads, moves = self.read(self.m, 0, buffer, 512)
            self.assertEqual((status, reads), (512, 0), hex(buffer))
            self.assertEqual(self.bytes_at(buffer, 512), self.want[:512])
            self.assertEqual(self.bytes_at(buffer - 16, 16), b"\xA5" * 16)
            self.assertEqual(self.bytes_at(buffer + 512, 16), b"\x5A" * 16)
            self.assertEqual(sum(moves.values()), 512, moves)
            self.assertTrue({src for src, _ in moves} <= self.cache_pages)
            self.assertEqual({dst for _, dst in moves},
                             self.caller_pages(buffer, 512))

    def test_partial_blocks_seeks_and_the_end_of_file(self):
        # Inside block 1 to inside block 3: three slot copies.
        status, reads, moves = self.read(self.m, 700, 0x1000, 1000)
        self.assertEqual((status, reads), (1000, 0))
        self.assertEqual(self.bytes_at(0x1000, 1000), self.want[700:1700])
        self.assertEqual(sum(moves.values()), 1000)
        # Across the short last block to the end of the file.
        tail_at = (self.size // 512) * 512 - 16
        status, reads, moves = self.read(self.m, tail_at, 0x1000, 1024)
        self.assertEqual((status, reads), (self.size - tail_at, 0))
        self.assertEqual(self.bytes_at(0x1000, self.size - tail_at), self.want[tail_at:])
        self.assertEqual(sum(moves.values()), self.size - tail_at)
        # At the end, and past it: nothing.
        self.assertEqual(self.read(self.m, self.size, 0x1000, 16)[:2], (0, 0))
        self.assertEqual(self.read(self.m, 7000, 0x1000, 16)[:2], (0, 0))
        # The last byte alone.
        status, reads, moves = self.read(self.m, self.size - 1, 0x1000, 1)
        self.assertEqual((status, reads), (1, 0))
        self.assertEqual(self.bytes_at(0x1000, 1), self.want[self.size - 1:])

    def test_a_mixed_read_fills_only_what_the_cache_lacks(self):
        """With blocks 1-2 cached and block 0 not: block 0 comes from the
        card through the ring (and into the cache), 1-2 straight from
        their slots."""
        for handle in (self.m, self.s):
            self.close(handle)
        self.close(self.open_writer("/fs/M.EXE"))    # drops the cache
        self.m = self.open_ro("/fs/M.EXE")
        # The cache was dropped, so no read-ahead: just blocks 1-2.
        status, reads, _ = self.read(self.m, 512, 0x1000, 1024)
        self.assertEqual((status, reads), (1024, 2))
        ring = {self.ring_page}
        status, reads, moves = self.read(self.m, 0, 0x1000, 1536)
        self.assertEqual((status, reads), (1536, 1))
        self.assertEqual(self.bytes_at(0x1000, 1536), self.want[:1536])
        page0 = self.caller_pages(0x1000, 1536)
        from_ring = sum(v for (src, dst), v in moves.items()
                        if src in ring and dst in page0)
        from_cache = sum(v for (src, dst), v in moves.items()
                         if src in self.cache_pages and dst in page0)
        to_cache = sum(v for (src, dst), v in moves.items()
                       if src in ring and dst in self.cache_pages)
        self.assertEqual((from_ring, from_cache, to_cache),
                         (512, 1024, 512), moves)
        # Now every block is cached: the whole range from the cache.
        status, reads, moves = self.read(self.m, 0, 0x1000, 512)
        self.assertEqual((status, reads), (512, 0))

    def open_writer(self, path):
        return self.bind(self.z, path, KFS_O_READ | 0x02)  # KFS_O_WRITE

    def test_writes_and_truncation_reach_later_hits(self):
        """A write through another handle, then a truncation: the cache
        never serves the bytes they replaced."""
        self.close(self.m)
        writer = self.open_writer("/fs/M.EXE")
        self.put(self.z, 0x1000, b"overwritten!")
        self.assertEqual(self.raw_call(writer, self.KFILE_OP_WRITE, 0x1000,
                                       12, 0), (12, 0))
        self.close(writer)
        want = b"overwritten!" + self.want[12:]
        self.m = self.open_ro("/fs/M.EXE")
        self.assertEqual(self.read(self.m, 0, 0x1000, 4096)[0], 4096)
        self.assertEqual(self.read(self.m, 4096, 0x1000, self.size - 4096)[0],
                         self.size - 4096)
        self.assertEqual(self.read(self.s, 0, 0x1000, 512)[0], 512)
        status, reads, moves = self.read(self.m, 0, 0x1000, 512)
        self.assertEqual((status, reads), (512, 0))
        self.assertEqual(self.bytes_at(0x1000, 512), want[:512])
        self.close(self.m)
        writer = self.open_writer("/fs/M.EXE")
        self.assertEqual(self.raw_call(
            writer, self.KFILE_OP_TRUNCATE,
            de=600), (0, 0))
        self.close(writer)
        self.m = self.open_ro("/fs/M.EXE")
        status, reads, _ = self.read(self.m, 512, 0x1000, 512)
        self.assertEqual(status, 88)
        self.assertEqual(self.bytes_at(0x1000, 88), want[512:600])

    def test_the_nucleus_refuses_what_the_driver_may_not_name(self):
        """kos_bulk_copy_out from the IOC-FAT handler of a read with a
        16-byte OUT buffer: the extent, the buffer's range, a zero length,
        and two non-live request indexes are refused.
        Low token bits do not select another request. The joystick driver
        has no bulk extent at all, and a request without an OUT buffer
        grants no copy."""
        z = self.z
        name = "_kos_bulk_copy_out"
        results = {}

        def checks(_z):
            token = z.ix
            for label, tok, offset, bulk, length in (
                    ("good", token, 4, 0, 8),
                    ("extent_end", token, 0, self.EXTENT - 4, 8),
                    ("extent_wrap", token, 0, 0xFFFC, 8),
                    ("buffer_end", token, 12, 0, 8),
                    ("buffer_offset", token, 17, 0, 1),
                    ("zero", token, 0, 0, 0),
                    ("not_live", token ^ 0x2000, 0, 0, 8),
                    ("forged_index", token ^ 0xE000, 0, 0, 8),
                    ("ignored_low_bits", token | 0x0009, 0, 0, 8)):
                results[label] = self.inject(name, hl=tok, de=offset,
                                             stack=(bulk, length))

        self.put(z, 0x1000, b"\xEE" * 16)
        self.seek(self.m, 0)
        self.actions = [checks]
        status, carry = self.raw_call(self.m, KFILE_OP_READ, 0x1000, 16,
                                      DESC_OUT)
        self.assertEqual((status, carry), (16, 0))
        self.assert_user_return()
        self.assertEqual(results, {
            "good": 8, "extent_end": self.EINVAL,
            "extent_wrap": self.EINVAL, "buffer_end": self.EINVAL,
            "buffer_offset": self.EINVAL, "zero": self.EINVAL,
            "not_live": self.EINVAL, "forged_index": self.EINVAL,
            "ignored_low_bits": 8})
        # The read wrote its 16 bytes over the injected copy.
        self.assertEqual(self.bytes_at(0x1000, 16), self.want[:16])
        # Wrong direction (the sound write's IN buffer), no buffer, and an
        # OUT buffer from a driver without a bulk extent.
        seen = []

        def attempt(_z):
            seen.append(self.inject(name, hl=z.ix, de=0, stack=(0, 8)))

        self.actions = [attempt]
        self.assertEqual(self.raw_call(self.sound, self.SOUND_WRITE,
                                       self.BUFFER, 2, DESC_IN)[1], 0)
        self.actions = [attempt]
        self.assertEqual(self.raw_call(self.joy, KJOY_OP_READ), (0, 0))
        self.actions = [attempt]
        self.assertEqual(self.raw_call(self.joy, KJOY_OP_READ, 0x1000, 8,
                                       DESC_OUT)[1], 0)
        self.assertEqual(seen, [self.EINVAL] * 3)
        self.assert_user_return()

    def test_interrupts_during_the_copy(self):
        """An NMI, then the timer's interrupt, taken in the middle of a
        cache hit's byte move (the copy windows hold the cache's and the
        caller's pages; the interrupt's handler maps the domain over
        them): the bytes, the status and the mapping come out exact.  The
        handler itself may not copy (-KOS_EBUSY)."""
        z = self.z
        state = {}

        def nmi(m):
            if ("nmi" not in state and m.rd(m.pc) == 0xED and
                    m.rd(m.pc + 1) == 0xA0 and
                    m.mapper.physical(m.hl) >> 13 in self.cache_pages and
                    m.bc == 300):
                state["nmi"] = m.nmi_count
                m.nmi_pending = True

        self.watch = nmi
        status, reads, moves = self.read(self.m, 0, 0x1000, 512)
        self.assertEqual((status, reads), (512, 0))
        self.assertEqual(z.nmi_count, state["nmi"] + 1)
        self.assertEqual(self.bytes_at(0x1000, 512), self.want[:512])
        self.assertEqual(sum(moves.values()), 512)

        handler = []

        def irq(m):
            if ("irq" not in state and m.rd(m.pc) == 0xED and
                    m.rd(m.pc + 1) == 0xA0 and
                    m.mapper.physical(m.hl) >> 13 in self.cache_pages and
                    m.bc == 300):
                state["irq"] = tuple(m.mapper.entries[5:7])
                m.assert_int(TestIrqTrampoline.CTC2_VECTOR)
            elif ("irq" in state and not handler and
                  0x5F00 <= m.sp < 0x6000 and
                  m.pc >= 0x6000):
                handler.append(tuple(m.mapper.entries[3:7]))
                handler.append(self.inject("_kos_bulk_copy_out",
                                           hl=state["token"], de=0,
                                           stack=(0, 8)))

        self.watch = irq
        self.seek(self.m, 0)
        self.moves.clear()
        self.actions = [lambda m: state.__setitem__("token", m.ix)]
        status, carry = self.raw_call(self.m, KFILE_OP_READ, 0x1A00, 512,
                                      DESC_OUT, enabled=True)
        self.assertEqual((status, carry), (512, 0))
        prepared = self.prepared_pages("driver_small")
        self.assertEqual(handler, [tuple(prepared[3:7]), self.EBUSY])
        self.assertNotEqual(state["irq"], tuple(prepared[5:7]))
        self.assertEqual(self.bytes_at(0x1A00, 512), self.want[:512])
        self.assertEqual(sum(v for v in self.moves.values() if v >= 16),
                         512)


    def test_driver_copy_irq_rt_overlap_uses_exact_copy_stack(self):
        """Actual driver copy and IM2 gate plus existing legal RT handler.

        Instrumentation lives on the host. The RT handler is assembled from
        tests/rt/rt_handler.asm, placed in the owner's common RT region. No
        test push contributes to measured SP, and no copy executes in IRQ.
        """
        import pathlib
        import subprocess
        import tempfile
        z = self.z
        root = pathlib.Path(HERE).parent
        with tempfile.TemporaryDirectory() as directory:
            base = pathlib.Path(directory)
            subprocess.run(['sdasz80','-o',str(base/'rt.rel'),
                            str(root/'tests/rt/rt_handler.asm')], check=True)
            subprocess.run(['sdldz80','-i','-b','_CODE=0xFC10',
                            str(base/'rt.ihx'),str(base/'rt.rel')], check=True)
            subprocess.run(['makebin','-s','65536',str(base/'rt.ihx'),
                            str(base/'rt.bin')], check=True)
            handler = (base/'rt.bin').read_bytes()[0xFC10:0xFC1C]
        # Common RT bytes are isolated owner fixture storage, disjoint from
        # copy scratch/stacks and normal nucleus/common code.
        self.put(z, 0xFC10, handler)
        self.put(z, 0xF100, b'\x00\x00')
        vector = bytes(z.rd(0xEF08+i) for i in range(3))
        self.put(z, 0xEF08, b'\xC3\x10\xFC')
        top = self.syms["kos_driver_copy_stack_top"] & 0xFFFF
        low = self.syms["kos_driver_copy_stack"] & 0xFFFF
        self.assertEqual(top - low, 18)
        state = {"minimum": top}
        self.seek(self.m, 0)
        entry = self.syms["_kos_driver_copy"]
        move = self.syms["copy_dst_out"]
        irq_gate = self.syms["irq_common_entry"]

        def watch(m):
            in_stack = low <= m.sp <= top
            if in_stack:
                state["minimum"] = min(state["minimum"], m.sp)
            if ("irq" not in state and m.pc == entry and
                    m.mapper.physical(entry) == self.nucleus(entry)):
                state["entry_sp"] = m.sp
                state["return_pc"] = m.rd16(m.sp)
                state["entry_windows"] = tuple(m.mapper.entries)
            if (in_stack and "entry_sp" in state and "irq" not in state and
                    m.pc == move and m.mapper.physical(move) == self.nucleus(move) and m.iff1):
                self.assertEqual(m.sp, top - 10)
                state["irq"] = m.pc
                state["irq_sp"] = m.sp
                state["windows"] = tuple(m.mapper.entries)
                state["iff"] = (m.iff1, m.iff2)
                state["lower_guard"] = bytes(m.rd(low - 2 + i) for i in range(2))
                state["upper_guard"] = bytes(m.rd(top + i) for i in range(2))
                m.assert_int(TestIrqTrampoline.CTC2_VECTOR)
            if ("irq" in state and "nmi" not in state and m.pc == irq_gate and
                    m.sp < state["irq_sp"]):
                state["nmi"] = m.nmi_count
                m.nmi_pending = True
            if ("nmi" in state and "resumed" not in state and m.pc == state["irq"] and
                    m.sp == state["irq_sp"] and m.nmi_count == state["nmi"] + 1):
                self.assertEqual(tuple(m.mapper.entries), state["windows"])
                self.assertEqual((m.iff1, m.iff2), state["iff"])
                self.assertEqual(bytes(m.rd(low - 2 + i) for i in range(2)), state["lower_guard"])
                self.assertEqual(bytes(m.rd(top + i) for i in range(2)), state["upper_guard"])
                state["resumed"] = True
            if ("resumed" in state and "copy_returned" not in state and
                    m.pc == state["return_pc"]):
                self.assertEqual(m.sp, state["entry_sp"] + 8)
                self.assertEqual(tuple(m.mapper.entries), state["entry_windows"])
                state["copy_returned"] = True

        self.watch = watch
        try:
            status, carry = self.raw_call(self.m, KFILE_OP_READ, 0x1A00, 512,
                                          DESC_OUT, enabled=True)
        finally:
            self.watch = None
            self.put(z, 0xEF08, vector)
        self.assertEqual(carry,0)
        self.assertEqual(status, 512)
        self.assertIn('nmi',state)
        self.assertEqual(z.nmi_count,state['nmi']+1)
        self.assertLess(state["minimum"], state["irq_sp"])
        self.assertEqual(state["minimum"], low)
        self.assertTrue(state.get('resumed'))
        self.assertTrue(state.get('copy_returned'))
        self.assertEqual(z.rd(0xF100),1)
        self.assertTrue(z.iff1 and z.iff2)
        self.assert_user_return()
        self.assertEqual(self.bytes_at(0x1A00, 512), self.want[:512])
        print("production driver copy stack high-water", top-state["minimum"],
              "IRQ PC", hex(state["irq"]), "caller SP", hex(state["entry_sp"]))


class TestIpcCost(unittest.TestCase):
    """One null application call (KJOY_OP_READ: the joystick driver reads
    one latch, no descriptor) and one 512-byte read the IOC-FAT driver
    copies to the caller (a file block it has cached), from the shell's
    page 0 with interrupts masked. The test checks exact file bytes,
    successful null calls and the ordering of their measured costs."""

    def measure(self, replay):
        z = replay.start(card=True)
        replay.type_line(z, "cp /system/shell.exe /fs/S.EXE", CARD_PROMPT)
        replay.idle(z)
        joy = replay.bind(z, "/dev/input/joy/0")
        status, null_call = replay.call(z, joy, KJOY_OP_READ)
        self.assertEqual(status, 0)
        handle = replay.bind(z, "/fs/S.EXE", KFS_O_READ)
        buffer = 0x1A00
        reads = []
        for _ in range(2):
            replay.call(z, handle, KFILE_OP_SEEK, payload=bytes(5))
            status, tstates = replay.call(z, handle, KFILE_OP_READ,
                                          buffer, 512, DESC_OUT)
            self.assertEqual(status, 512)
            reads.append(tstates)
        with open(os.path.join(ROOT, replay.STORE, "shell.exe"),
                  "rb") as source:
            want = source.read(512)
        self.assertEqual(bytes(z.rd(buffer + i) for i in range(512)), want)
        return null_call, reads[1]

    def test_calls_return_the_exact_file_bytes(self):
        replay = ProductionShellReplay.open(SYSTEM_DIR, SYSTEM_IMAGE, SYSTEM_MAP)
        null_call, read = self.measure(replay)
        self.assertGreater(null_call, 0)
        self.assertGreater(read, null_call)


class TestLoaderCacheHits(unittest.TestCase):
    """Read the cold executable through IOC-FAT into child pages. Only
    the final prefix comes from cache. A second run needs no card reads.
    The program is smaller than the cache of 16 KiB. It wants a desktop and
    ends with status 31 without one."""

    def run_counting(self, replay, z, line, expect):
        hits = []
        since = len(z.glyphs)
        reads = (z.hid.CMD_FS2_READ, z.hid.CMD_FS2_READ_RUN)

        def requests():
            return sum(z.hid.fs2_counts[k] for k in reads)

        def copied(_step):
            if z.mapper.dat_bank == 0 and z.mapper.physical(z.pc) == replay.nucleus(z.pc):
                # Caller offset in DE. Stack words after the return address
                # are the bulk offset followed by the byte count.
                hits.append((requests() - before, z.de, z.rd16(z.sp+2), z.rd16(z.sp+4)))

        def tick(_step):
            replay.pump(z)
            return expect in "".join(z.glyphs[since:])

        before = requests()
        z.hid.hid_queue.extend(line.encode("ascii") + b"\r")
        self.assertIsNotNone(replay.drive(
            z, STEP_LIMIT, watch={replay.syms["_kos_bulk_copy_out"]},
            hook=copied, tick=tick), line)
        return requests()-before, hits

    def runs(self, replay, z):
        with open(os.path.join(ROOT, "build/sys/user/zlink.exe"), "rb") as source:
            program = source.read()
        self.assertTrue(4096 < len(program) <= 16384)
        z.hid.fs2_add("M.EXE", program)
        counts = []
        for _ in range(2):
            since = len(z.glyphs)
            counts.append(self.run_counting(replay, z, "/M.EXE", CARD_PROMPT))
            self.assertIn("[exit 31]", "".join(z.glyphs[since:]))
        return len(program), counts

    def test_a_cached_program_loads_from_the_cache(self):
        replay = ProductionShellReplay.open(SYSTEM_DIR, SYSTEM_IMAGE, SYSTEM_MAP)
        size, ((cold, first), (warm, second)) = self.runs(replay, replay.start(card=True))
        self.assertGreater(cold, 0)
        self.assertEqual(first, [(cold, 0, 40, 256)])
        self.assertEqual(warm, 0)
        self.assertGreaterEqual(len(second), 8)
        self.assertEqual(sum(hit[3] for hit in second), size)


if __name__ == "__main__":
    unittest.main()
