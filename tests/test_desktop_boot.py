#!/usr/bin/env python3
"""Production root choices, terminal ownership and bounded recovery.

Build with make boot-fallback-selftest. All boots start at reset. Fault
fixtures change only a packed store or a checked call at its mapped entry.
"""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
from replay import (ROOT, STEP_LIMIT, ProductionConsoleReplay, read_symbols,
                    romfspack, splice_store)

LOCAL = Path(ROOT) / "build/sys"
PROMPT = "/system> "
# The cup menu of the desktop, down to the shell.
SHELL = b"\x1b[21~" + b"\x1b[B" * 3 + b"\r"
# Applications in the same menu, first entry.
FIRST_APP = b"\x1b[21~" + b"\x1b[B" + b"\x1b[C" + b"\r"
DESKTOP, FAILED = 0x4B56, 0x4B45


class TestDesktopBoot(unittest.TestCase):
    def setUp(self):
        self.r = ProductionConsoleReplay.open("build", "konaos.bin")

    def start(self, keys=b"", card=False, omit=(), bad=None):
        if omit or bad:
            files = []
            for name, entry in self.r.romfs_entries().items():
                if name in omit:
                    continue
                data = entry["payload"]
                if name == bad:
                    data = bytes([data[0] ^ 1]) + data[1:]
                files.append((name.encode(), entry["flags"], data))
            store = romfspack.build_image(files, self.r.geometry())
            self.r.image = splice_store(self.r.image, store)
        z = self.r.make_cpu(card, {"NOTE.TXT": b"private"} if card else None)
        z.hid.hid_queue.extend(keys)
        z.vdp.frame_period = 166667
        z.vdp.duration_model = True
        return z

    def reach(self, z, program, symbol, reads=None):
        """Match both the working mapping and the linked instruction bytes."""
        directory = LOCAL / ("kview/user" if program == "kview" else "user")
        names = read_symbols(directory / program / (program + ".map"))
        # The start of KView lies in an overlay. Its resident entry does not.
        at = names.get("__vn_" + symbol) or names["_" + symbol]
        exe = (LOCAL / "modules" / (program + ".exe")).read_bytes()
        off = int.from_bytes(exe[24:28], "little") + at - 0x100
        code = exe[off:off + 8]
        self.assertEqual(len(code), 8)

        watch = {at}
        ipc = self.r.syms["_kos_ipc_call"]
        if reads is not None:
            watch.add(ipc)
            ep = self.r.checked_link["drivers"]["hid"]["endpoints"][0]["number"]

        def active(_):
            if (reads is not None and z.pc == ipc and z.mapper.dat_bank == 0 and
                    z.mapper.physical(ipc) == self.r.nucleus_address(ipc) and
                    z.a == ep and z.rd(z.de) == 2):
                reads.append(z.pc)
            if z.pc != at:
                return
            if (z.mapper.map_enable and z.mapper.dat_bank == 1 and
                    bytes(z.rd(at + i) for i in range(8)) == code):
                return True

        self.assertIsNotNone(self.r.drive(z, STEP_LIMIT, watch, active),
                             (program, symbol, bytes(z.sio_tx)[-140:]))

    def identity(self, z, nested=False):
        """One running root, or one suspended root plus its running child."""
        rows = [self.r.process_bytes(z, i, 0, 54) for i in range(32)]
        pid = self.r.read(z, "_process_running_pid")
        active = 1
        if pid == int(nested) and rows[pid][49] == 4:
            # A renderer sample can land inside the WAIT gate after the
            # row was marked waiting but before the scheduler detached it.
            # Require completion at interruptible system idle without input.
            if z.mapper.dat_bank:
                # The common IRQ entry saves the outgoing DAT before
                # selecting system. Only accept its masked RRA sample.
                self.assertFalse(z.iff1)
                self.assertEqual(z.pc, self.r.syms["irq_common_entry"] + 0x28)
                self.assertEqual(z.rd(z.pc), 0x1F)
                self.assertEqual(z.mapper.entries[8], rows[pid][21])
            self.assertEqual(self.r.process_bytes(z, pid, 64, 1), b"\3")
            self.assertEqual(z.run(18_000, halt=True)[0], "halt")
            self.assertTrue(z.iff1)
            pid = self.r.read(z, "_process_running_pid")
            self.assertEqual(pid, 255)
            rows = [self.r.process_bytes(z, i, 0, 54) for i in range(32)]
        if pid == 255:
            # The prompt can have reached a completed WAIT_INPUT before
            # the renderer observer returns. The OS owns the idle stack.
            self.assertFalse(z.mapper.dat_bank)
            pid = int(nested)
            self.assertEqual(self.r.process_bytes(z, pid, 64, 1), b"\3")
            active = 4
        self.assertEqual(pid, int(nested))
        self.assertEqual([r[49] for r in rows], ([4, active] + [0]*30 if nested
                                                else [active] + [0]*31))
        self.assertEqual(rows[0][53], 0xff)
        self.assertTrue(rows[0][51] & 1)
        if nested:
            self.assertEqual(rows[1][53], 0)
            self.assertFalse(rows[1][51] & 1)
        if z.mapper.dat_bank == 1:
            self.assertEqual(z.mapper.entries[8], rows[pid][21])
        return rows[0][21]

    def desktop(self, z, nested=False):
        """KView, its file browser, and perhaps a shell. Return KView's page."""
        def alive(_=None):
            return [r for r in (self.r.process_bytes(z, i, 0, 54) for i in range(32)) if r[49]]
        # Beside a shell KView looks at the mouse now and then.
        def ready(_):
            rows = alive()
            return len(rows) >= 2 + nested and (not nested or all(
                r[49] == 4 for r in rows if r[53] == 0xff))
        self.assertIsNotNone(self.r.drive(z, STEP_LIMIT, tick=ready, every=1023))
        rows = alive()
        self.assertEqual(len(rows), 2 + nested)
        root = [r for r in rows if r[53] == 0xff]
        self.assertEqual(len(root), 1)
        if nested:
            self.assertEqual(root[0][49], 4)
        return root[0][21]

    def root(self, z):
        """The browser has ended, only one program is left."""
        rows = [r for r in (self.r.process_bytes(z, i, 0, 54) for i in range(32)) if r[49]]
        self.assertEqual([r[53] for r in rows], [0xff])

    def line(self, z, text, prompt=PROMPT):
        since = len(z.glyphs)
        z.hid.hid_queue.extend(text.encode() + b"\r")
        self.r.run_to(z, prompt, since=since)
        return self.r.trace(z, since)

    def test_local_root_and_clean_restart_with_and_without_card(self):
        for card in (False, True):
            with self.subTest(card=card):
                z = self.start(card=card)
                self.reach(z, "kview", "desk_wait")
                self.desktop(z)
                self.assertNotIn(b"boot: ", bytes(z.sio_tx))
                prompt = "/> " if card else PROMPT
                z.hid.hid_queue.append(27)
                self.r.run_to(z, prompt)
                self.root(z)
                self.assertIn("owned\n", self.line(z, "echo owned", prompt))
                self.assertIn(b"boot: /system/kview.exe exit 0", bytes(z.sio_tx))
                z.hid.hid_queue.extend(b"desktop\r")
                self.reach(z, "kview", "desk_wait")
                self.desktop(z)
                self.assertIn(b"boot: /system/shell.exe exit 19286", bytes(z.sio_tx))
                self.assertEqual(bytes(z.sio_tx).count(b"boot: "), 2)

    def test_system_shell_is_a_child_and_returns_to_the_same_desktop(self):
        for card in (False, True):
            with self.subTest(card=card):
                z = self.start(card=card)
                self.reach(z, "kview", "desk_wait")
                page = self.desktop(z)
                z.hid.hid_queue.extend(SHELL)
                prompt = "/> " if card else PROMPT
                self.r.run_to(z, prompt)
                self.assertEqual(self.desktop(z, nested=True), page)
                self.assertIn("desktop:", self.line(z, "desktop", prompt))
                z.hid.hid_queue.extend(b"exit\r")
                self.reach(z, "kview", "desk_wait")
                self.assertEqual(self.desktop(z), page)
                self.assertNotIn(b"boot: ", bytes(z.sio_tx))

    def test_armed_desktop_releases_and_recovers_mouse_across_launch(self):
        """Exercise a real detached POINTER wait before each launch."""
        for refuse in (False, True):
            with self.subTest(refuse=refuse):
                z = self.start(card=True)
                peer = z.hid
                peer.level = 77
                peer.mouse_mount()
                peer.mouse_event()
                peer.fs2_add("APPS", directory=True)
                # Without the mark of a text program, so it gets the display.
                exe = bytearray((LOCAL / "user/tui_mouse.exe").read_bytes())
                exe[6] = 0
                peer.fs2_add("APPS/TUI.EXE", bytes(exe))

                def idle(owner):
                    # Owner is the encoded PID plus one, or zero for none.
                    def armed(_):
                        return (z.halted and z.iff1 and not z.mapper.dat_bank and
                                not peer.hid_pending() and
                                self.r.read(z, "_process_running_pid") == 255 and
                                peer.notify_mask == (3 if owner else 1) and
                                self.r.read(z, "_input_mouse_owner") == owner)
                    self.assertIsNotNone(self.r.drive(z, 18_000_000,
                                                     tick=armed, every=1023),
                                         (owner, peer.notify_mask, z.pc))

                self.reach(z, "kview", "desk_wait")
                page = self.desktop(z)
                idle(1)
                tag = self.r.read(z, "_input_mouse_tag")
                self.assertNotEqual(tag, 0)
                peer.hid_queue.extend(FIRST_APP)
                self.reach(z, "kview", "kos_exec_options")
                self.assertEqual(self.r.read(z, "_input_mouse_owner"), 0)

                if refuse:
                    # Change only the checked request after prepare().
                    # The real EXEC must refuse it and KView must resume.
                    request = z.hl

                    def message():
                        return bytes(z.rd(request + i) for i in range(62)).split(b"\0")[0]

                    self.assertEqual(message(), b"/fs/apps/TUI.EXE")
                    z.wr(request + 1, ord("x"))
                    self.reach(z, "kview", "desk_wait")
                    at = read_symbols(LOCAL / "kview/user/kview/kview.map")["_alert"]
                    said = bytes(z.rd(at + i) for i in range(18))
                    self.assertEqual(said, b"TUI.EXE: Not found")
                    peer.hid_queue.append(13)
                    self.reach(z, "kview", "desk_wait")
                else:
                    idle(3)
                    peer.mouse_event(1, -231, -80)
                    idle(3)
                    peer.mouse_event()
                    idle(3)
                    peer.hid_queue.append(27)
                    self.r.run_to(z, "example?")
                    idle(3)
                    peer.hid_queue.append(13)
                    self.r.run_to(z, "TUI MOUSE PASS mouse=1 checked=1")
                    self.reach(z, "kview", "desk_wait")

                self.assertEqual(self.desktop(z), page)
                idle(1)
                self.assertEqual(self.r.read(z, "_input_mouse_tag"), tag)
                peer.mouse_event(0, 5, 0)
                self.reach(z, "kview", "desk_wait")
                idle(1)
                self.assertNotIn(b"boot: ", bytes(z.sio_tx))

    def test_override_is_a_bounded_bare_escape_sample(self):
        for keys in (b"x", b"\x1b[B", b"\x1b" * 7 + b"x"):
            with self.subTest(keys=keys):
                z = self.start(keys)
                self.reach(z, "kview", "main")
                self.identity(z)
        for keys in (b"\x1b", b"\x1b" * 4, b"\x1b" * 8 + b"x"):
            with self.subTest(keys=keys):
                z = self.start(keys)
                reads = []
                self.reach(z, "shell", "main", reads)
                self.assertEqual(len(reads), min(8, len(keys) + 1))
                self.identity(z)
                self.assertNotIn(b"boot: ", bytes(z.sio_tx))

    def test_visible_ipc_error_after_escape_selects_desktop(self):
        z = self.start(b"\x1b")
        at = self.r.syms["_kos_ipc_call"]
        ep = self.r.checked_link["drivers"]["hid"]["endpoints"][0]["number"]
        calls = []

        def getc(_):
            if (z.mapper.dat_bank == 0 and z.mapper.physical(at) ==
                    self.r.nucleus_address(at) and z.a == ep and z.rd(z.de) == 2):
                calls.append(z.pc)
                if len(calls) == 2:
                    return True

        self.assertIsNotNone(self.r.drive(z, STEP_LIMIT, {at}, getc))
        z.pc, z.de = z.pop16(), 0xfff6  # -KOS_EIO
        self.reach(z, "kview", "main")
        self.identity(z)

    def test_root_control_collisions_and_nested_status(self):
        z = self.start(b"\x1b")
        self.r.run_to(z, PROMPT)
        for index, status in enumerate((DESKTOP, FAILED), 1):
            self.line(z, "exit %d" % status)
            self.identity(z)
            self.assertEqual(bytes(z.sio_tx).count(b"shell.exe exit 10\r\n"), index)
        self.assertIn("usage: desktop", self.line(z, "desktop extra"))
        for status in (DESKTOP, FAILED, 65535):
            self.line(z, "shell")
            self.identity(z, nested=True)
            self.assertIn("desktop:", self.line(z, "desktop"))
            self.assertIn("[exit %d]" % status, self.line(z, "exit %d" % status))
            self.identity(z)
        self.assertEqual(bytes(z.sio_tx).count(b"boot: "), 2)

    def test_control_values_from_other_roots_are_ordinary_results(self):
        for status in (DESKTOP, FAILED):
            with self.subTest(status=status):
                self.r = ProductionConsoleReplay.open("build", "konaos.bin")
                z = self.start(omit=("shell.exe",))
                self.reach(z, "kview", "main")
                z.pc, z.de = z.pop16(), status
                self.reach(z, "monitor", "main")
                z.pc, z.de = z.pop16(), status
                self.assertIsNotNone(self.r.drive(z, STEP_LIMIT,
                                                  tick=lambda _: z.halted and not z.iff1))
                trace = bytes(z.sio_tx)
                self.assertIn(b"kview.exe exit %d" % status, trace)
                self.assertIn(b"shell.exe failed 34", trace)
                self.assertIn(b"monitor.exe exit %d" % status, trace)
                self.assertEqual(trace.count(b"boot: "), 3)

    def test_validation_root_rejects_desktop_and_stays_in_place(self):
        self.r = ProductionConsoleReplay.open("build-validation", "konaos.bin")
        z = self.start()
        self.r.run_to(z, PROMPT)
        self.assertIn("desktop:", self.line(z, "desktop"))
        self.identity(z)
        self.assertNotIn(b"boot: ", bytes(z.sio_tx))

    def test_console_lost_cannot_forward_a_child_request(self):
        z = self.start(b"\x1b")
        self.r.run_to(z, PROMPT)
        z.hid.hid_queue.extend(b"/system/shell.exe\r")
        self.reach(z, "shell", "console_run")
        page, ret = self.identity(z), z.rd16(z.sp)
        since = len(z.glyphs)
        self.r.run_to(z, PROMPT, since=since)
        self.identity(z, nested=True)
        z.hid.hid_queue.extend(b"exit 19286\r")

        def parent(_):
            if z.mapper.dat_bank == 1 and z.mapper.entries[8] == page:
                return True

        self.assertIsNotNone(self.r.drive(z, STEP_LIMIT, {ret}, parent))
        self.identity(z)
        # The real child supplied the collision. Change only the parent's
        # console_run disposition, leaving the output status untouched.
        z.de = 3  # CONSOLE_LOST
        self.r.run_to(z, PROMPT, since=len(z.glyphs))
        self.assertIn(b"boot: /system/shell.exe exit 10\r\n", bytes(z.sio_tx))
        self.identity(z)

    def test_desktop_load_and_setup_failures_go_to_shell_once(self):
        for problem, expected in (("missing", b"failed 34"), ("bad", b"failed 49"),
                                  ("setup", b"exit 65533")):
            with self.subTest(problem=problem):
                self.r = ProductionConsoleReplay.open("build", "konaos.bin")
                z = self.start(omit=("kview.exe",) if problem == "missing" else (),
                               bad="kview.exe" if problem == "bad" else None)
                if problem == "setup":
                    self.reach(z, "kview", "keyboard_open")
                    z.pc, z.de = z.pop16(), 0xfffd
                self.r.run_to(z, PROMPT)
                self.identity(z)
                self.assertIn(b"boot: /system/kview.exe " + expected, bytes(z.sio_tx))
                self.line(z, "exit")
                self.assertEqual(bytes(z.sio_tx).count(b"boot: /system/kview.exe"), 1)

    def test_shell_setup_failure_and_monitor_quit(self):
        z = self.start(b"\x1b")
        self.reach(z, "shell", "console_start")
        z.pc, z.de = z.pop16(), 0xffff
        self.r.run_to(z, "Z80> ")
        self.identity(z)
        self.assertIn(b"shell.exe exit 19269", bytes(z.sio_tx))
        self.line(z, "q")
        self.assertIn(b"monitor.exe exit 0", bytes(z.sio_tx))
        self.identity(z)

    def test_monitor_load_and_setup_failures_halt(self):
        for setup in (False, True):
            with self.subTest(setup=setup):
                self.r = ProductionConsoleReplay.open("build", "konaos.bin")
                omit = ["kview.exe", "shell.exe"]
                if not setup:
                    omit.append("monitor.exe")
                z = self.start(omit=omit)
                if setup:
                    self.reach(z, "monitor", "console_start")
                    z.pc, z.de = z.pop16(), 0xffff
                self.assertIsNotNone(self.r.drive(z, STEP_LIMIT,
                                                  tick=lambda _: z.halted and not z.iff1))
                trace = bytes(z.sio_tx)
                self.assertIn(b"kview.exe failed 34", trace)
                self.assertIn(b"shell.exe failed 34", trace)
                self.assertIn(b"monitor.exe " + (b"exit 514" if setup else b"failed 34"), trace)
                self.assertEqual(trace.count(b"boot: "), 3)

    def test_hwtest_on_a_card_refuses_before_scratch_work(self):
        z = self.start(b"\x1b", card=True)
        z.hid.fs2_add("HWTEST.EXE", (LOCAL / "user/hwtest.exe").read_bytes())
        self.r.run_to(z, "/> ")
        self.line(z, "hwtest", "/> ")
        self.assertIn(b"use the validation image", bytes(z.sio_tx))
        self.assertEqual(set(z.hid.fs2_files), {("NOTE.TXT",), ("HWTEST.EXE",)})


if __name__ == "__main__":
    unittest.main()
