"""Hardware exerciser static contract.

The validation store carries a feature exerciser (`/system/hwtest.exe`)
and the outcome programs it runs, and the monitor gains the command that
starts it.  `test_hwtest_sim.py` replays the outcomes in the simulator;
this module pins what a replay cannot see: the runner's source surface,
the `stage` option the reused programs gained, the monitor command, the
production store's new entries and the build/smoke wiring.
"""

import json
import os
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, HERE)

import mapcheck  # noqa: E402
from maptools import evaluate, parse_c_header  # noqa: E402

RUNNER = os.path.join(ROOT, "tests", "hwtest", "hwtest.c")
FS_PROGRAM = os.path.join(ROOT, "tests", "fs", "fs_selftest.c")
FS_CHILD = os.path.join(ROOT, "tests", "fs", "fs_child.c")
XMEM_PROGRAM = os.path.join(ROOT, "tests", "xmem", "xmem_selftest.c")
MONITOR = os.path.join(ROOT, "user", "monitor", "monitor.c")
MONITOR_EXEC = os.path.join(ROOT, "user", "monitor", "monitor_exec.c")
MONITOR_HDR = os.path.join(ROOT, "user", "monitor", "monitor.h")
MAKEFILE = os.path.join(ROOT, "Makefile")
SYSTEM = os.path.join(ROOT, "systems", "validation.json")
SMOKE = os.path.join(ROOT, "tools", "serial_smoke.py")
MEMORY_INC = os.path.join(ROOT, "platform", "zephyr80", "private",
                          "memory.inc")
STORE = os.path.join(ROOT, "build-validation", "sys", "recovery.romfs")

# The store's program set: the launcher plus the exerciser and the images
# its stages run (the xmem family, the far program, the filesystem family
# and the stopwatch program).
STORE_PROGRAMS = ("monitor.exe", "hwtest.exe", "timer.exe",
                  "xmem_selftest.exe", "xmem_child.exe", "xmem_far.exe",
                  "fs_selftest.exe", "fs_child.exe")

# The store the exerciser shares with everything else.
STORE_CAPACITY = 0x48000


def read(path):
    with open(path, "r", errors="replace") as handle:
        return handle.read()


class TestExerciserProgram(unittest.TestCase):
    """`tests/hwtest/hwtest.c`: the store's runner."""

    def test_the_runner_removes_the_card_program_it_staged(self):
        text = read(RUNNER)
        self.assertIn('#define HW_PROGRAM "/fs/HWTEST/CHILD.EXE"', text)
        remove = text[text.index("static void hw_scratch_remove"):]
        remove = remove[:remove.index("\n}\n")]
        self.assertIn("unlink(HW_PROGRAM)", remove)

    def test_it_runs_the_three_stage_programs_from_the_store(self):
        text = read(RUNNER)
        for path in ('"/system/xmem_selftest.exe"', '"/system/xmem_far.exe"',
                     '"/system/fs_selftest.exe"'):
            self.assertIn(path, text)
        self.assertIn("foreground(path, tail)", text)
        shared = read(os.path.join(ROOT, "tests", "foreground.h"))
        self.assertEqual(shared.count("console_run(path, tail, &status)"), 1)
        self.assertIn("if (rc < 0) return rc", shared)
        self.assertIn("if (rc == CONSOLE_LOST) exit(1)", shared)
        self.assertIn("return status", shared)
        self.assertIn('#include "kos.h"', text)

    def test_the_stage_option_is_a_tail_not_a_copy(self):
        text = read(RUNNER)
        self.assertIn('XMEM_STAGE_TAIL "stage"', text)
        self.assertIn('FS_STAGE_TAIL   "stage"', text)

    def test_every_card_write_stays_inside_the_scratch_directory(self):
        text = read(RUNNER)
        self.assertIn('HW_DIR    "/fs/HWTEST"', text)
        for name in ("HW_FILE", "HW_RENAMED", "HW_SUBDIR", "HW_CHILD"):
            self.assertIn(name, text)
        # The stage removes the whole footprint and proves the directory
        # it made is gone again, so a failing run leaves no trace either.
        self.assertIn("rmdir(HW_DIR)", text)
        self.assertIn("stat(HW_DIR", text)
        self.assertIn("-KOS_ENOENT", text)
        # Every card path the runner names is one of the scratch names;
        # `/fs/nosuch` is the deliberate absent-path row and `/fs` itself
        # the card root the namespace stage enumerates.
        for literal in text.split("/fs/")[1:]:
            name = literal.split('"')[0]
            self.assertTrue(name.startswith("HWTEST") or name == "nosuch",
                            "/fs/%s is outside the scratch directory" % name)

    def test_it_reports_on_the_console_and_the_serial_lane(self):
        text = read(RUNNER)
        self.assertIn('LANE_NAME    "/dev/serial/0"', text)
        self.assertIn("KOS_TYPE_SERIAL", text)
        self.assertIn("KSIO_OP_WRITE", text)
        # The console comes first, so a lane that fails cannot cost the
        # owner the visible transcript.
        self.assertLess(text.index("console_write(text, length)"),
                        text.index("hw_lane_write(text, length)"))

    def test_every_program_runs_with_no_handle_held(self):
        text = read(RUNNER)
        # A nested exec must not start against this runner's lane handle.
        run = text[text.index("static int hw_run"):]
        run = run[:run.index("\n}")]
        launch = "status = foreground(path, tail)"
        self.assertEqual(run.count(launch), 1)
        self.assertLess(run.index("hw_lane_close()"), run.index(launch))
        self.assertLess(run.index(launch), run.index("hw_lane_open()"))

    def test_the_summary_and_the_card_note_are_the_contract(self):
        text = read(RUNNER)
        self.assertIn('hw_name[] = "hwtest"', text)
        self.assertIn(" (card absent)", text)
        self.assertIn(" (card not writable)", text)
        self.assertIn('"PASS" : "FAIL"', text)
        # PASS exits 0 and FAIL exits 1: the status the monitor prints.
        self.assertIn("(passed == STAGE_COUNT) ? 0 : 1", text)


class TestTheTimerStageBoundsTheClock(unittest.TestCase):
    """The exerciser's timer stage: a wait that cannot hang, and a rate
    checked against CPU time of a calibrated length."""

    def setUp(self):
        self.env = parse_c_header(RUNNER)

    def test_the_wait_is_bounded_and_reports_the_stop(self):
        env = self.env
        self.assertEqual(evaluate(env["TIMER_WAIT_US"], env), 100000)
        text = read(RUNNER)
        self.assertIn("timer_wait_us(handle, TIMER_WAIT_US)", text)
        # The bounded poll's give-up is the row's reason, and the row
        # returns then and there: a dead clock is never waited on again.
        self.assertIn('"wait %d"', text)
        stage = text[text.index("static int hw_stage_timer"):]
        stage = stage[:stage.index("\n}")]
        self.assertLess(stage.index("timer_wait_us("),
                        stage.index("hw_timer_busy("))

    def test_the_rate_window_is_a_factor_of_two_either_way(self):
        env = self.env
        tstates = evaluate(env["TIMER_RATE_TSTATES"], env)
        counts = evaluate(env["TIMER_RATE_COUNTS"], env)
        factor = evaluate(env["TIMER_RATE_FACTOR"], env)
        # One count is 256 T-states, and the loop is about 100 ms of the
        # 10 MHz clock - the same CPU time the wait's floor measures.
        self.assertEqual(counts, tstates >> 8)
        self.assertEqual(evaluate(env["TIMER_WAIT_COUNTS"], env), 3906)
        self.assertLess(abs(tstates - 1000000), 100000)

        def passes(observed):
            # The stage's own comparison.
            return counts // factor <= observed <= counts * factor

        # The loop's own cost passes; the board's defect word (counter
        # mode: 189x) and a clock half or twice as slow as the constant
        # do not.
        self.assertTrue(passes(counts))
        self.assertFalse(passes(189 * counts))
        self.assertFalse(passes(counts // 3))

    def test_the_busy_loop_reads_no_clock(self):
        text = read(RUNNER)
        busy = text[text.index("static void hw_timer_busy"):]
        busy = busy[:busy.index("\n}")]
        self.assertNotIn("timer_now", busy)
        self.assertNotIn("timer_wait_us", busy)
        self.assertNotIn("call(", busy)
        # The window is applied to the readings around it, with the
        # observed counts printed when it fails.
        stage = text[text.index("static int hw_stage_timer"):]
        stage = stage[:stage.index("\n}")]
        self.assertIn("counts < TIMER_RATE_COUNTS / TIMER_RATE_FACTOR",
                      stage)
        self.assertIn("counts > TIMER_RATE_COUNTS * TIMER_RATE_FACTOR",
                      stage)
        self.assertIn('"rate %lu"', stage)


class TestTheExerciserReportsTheCodeItSaw(unittest.TestCase):
    """A failed row carries the answer, not just its name."""

    def test_every_code_row_prints_the_observed_code(self):
        text = read(RUNNER)
        self.assertIn("hw_check_status(", text)
        self.assertIn('"got %02x want %02x"', text)
        # An accepted call prints only what it got, a wrong type says both.
        self.assertIn("hw_check_accepted(", text)
        self.assertIn('"got %02x"', text)
        self.assertIn('"type %02x want %02x"', text)
        self.assertIn("hw_check_enum(", text)
        # The verdict line carries the first failure's detail.
        self.assertIn("ns_fail_detail", text)
        self.assertIn('"%s %s"', text)

    def test_the_namespace_and_card_rows_use_them(self):
        text = read(RUNNER)
        for label in ("bind-container", "bind-card-enodev", "chdir-card-enodev",
                      "table-emfile", "enum-card", "unbind-bad-handle"):
            self.assertIn('"%s"' % label, text)
        # The card-absent row compares the one documented no-media code.
        self.assertIn("chdir-card-enodev", text)
        self.assertIn("-KOS_ENODEV", text)


class TestReusedProgramOptions(unittest.TestCase):
    """`stage` is the one option the reused programs take."""

    def test_the_filesystem_program_confines_its_writes(self):
        text = read(FS_PROGRAM)
        self.assertIn('FS_STAGE_TAIL "stage"', text)
        self.assertIn('HW_DIR    "/fs/HWTEST"', text)
        for name in ("HW_FILE", "HW_RENAMED", "HW_SUBDIR"):
            self.assertIn(name, text)
        # Both the paths and the monitor handover follow the option; the
        # checks themselves are one list.
        self.assertIn("stage ? HW_FILE : FS_FILE", text)
        self.assertIn("stage ? HW_DIR : FS_DIR", text)
        self.assertIn("if (stage == 0) {", text)
        self.assertIn('foreground(CHILD, stage ? FS_STAGE_TAIL : "tail-42")',
                      text)

    def test_the_filesystem_program_execs_the_child_from_the_card(self):
        # The card-exec row: the same child, copied onto the
        # card, run from `/fs` - the bind path a driver-domain provider has to
        # read.  Both images' paths, one row pair.
        text = read(FS_PROGRAM)
        self.assertIn('#define FS_CHILD_PROGRAM "/fs/CHILD.EXE"', text)
        self.assertIn('#define HW_CHILD_PROGRAM "/fs/HWTEST/CHILD.EXE"', text)
        self.assertIn("copy_child_to_card(", text)
        self.assertIn('check("exec-card-copy", copy_child_to_card(copy))', text)
        self.assertIn('check("exec-card-status", status == CHILD_STATUS)',
                      text)
        self.assertIn("foreground(copy, stage ? FS_STAGE_TAIL : \"tail-42\")",
                      text)

    def test_the_child_takes_the_same_option(self):
        text = read(FS_CHILD)
        self.assertIn('#define CHILD_STAGE_FILE "/fs/HWTEST/CHILD.TMP"', text)
        self.assertIn('same(argv[0], CHILD_STAGE)', text)



class TestMonitorExecCommand(unittest.TestCase):
    """`X <path> [tail]` runs a program and returns to the prompt."""

    def test_the_command_runs_a_program_and_prints_its_status(self):
        text = read(MONITOR_EXEC)
        self.assertIn("void mon_cmd_exec(char *cursor)", text)
        self.assertEqual(text.count("launch = console_run(path, tail, &status)"), 1)
        self.assertIn("if (launch < 0)", text)
        # A failed exec reports the code, a normal exit the u16
        # status the runner's verdict travels in.
        self.assertIn("zrt_status_err_code(launch)", text)
        self.assertIn("if (launch == CONSOLE_LOST) exit(status)", text)
        self.assertIn('console_puts("exec: exit status 0x")', text)
        self.assertIn("mon_put_hex16((unsigned int)status)", text)
        # The help row and the dispatch are part of the command surface.
        self.assertIn("X path [tail]", read(MONITOR))
        self.assertIn("mon_cmd_exec(cursor)", read(MONITOR))
        self.assertIn("void mon_cmd_exec(char *cursor);", read(MONITOR_HDR))

    def test_the_monitor_reads_the_serial_lane_the_smoke_drives(self):
        text = read(MONITOR)
        self.assertIn('mon_lane_name[] = "/dev/serial/0"', text)
        # One consuming scan saves unselected input for the auxiliary lane.
        self.assertNotIn("KSIO_OP_POLL", text)
        self.assertNotIn("KSIO_OP_GETC", text)
        route = read(os.path.join(ROOT, "user", "sdk", "src", "con_route.c"))
        self.assertEqual(route.count("con_call(con_serial, KSIO_OP_GETC"), 1)
        self.assertIn("if (pending) return saved", route)
        poll = text[text.index("static int mon_getc(void)"):]
        poll = poll[:poll.index("\n}")]
        self.assertLess(poll.index("key_pending()"), poll.index("key_poll()"))
        self.assertLess(poll.index("key_poll()"), poll.index("console_aux_read()"))
        self.assertLess(poll.index("mon_lane_byte = 0u"), poll.index("key_poll()"))
        self.assertLess(poll.index("console_aux_read()"), poll.index("mon_lane_byte = 1u"))
        self.assertIn("mon_lane_call(KSIO_OP_PUTC, byte)", text)
        self.assertIn("if (mon_lane_byte != 0u)", text)


class TestValidationStore(unittest.TestCase):
    """The complete exerciser ships in the validation store."""

    def store(self):
        return json.loads(read(SYSTEM))["store"]

    def test_the_system_file_carries_the_exerciser_and_its_programs(self):
        # The store's full order is pinned where the store is read (the
        # HID and V9958 artifact tests); here every program the exerciser
        # needs must be present.  The packed entry's media type follows
        # from the name (tools/systemgen.py's store_type: `.exe` is EXE),
        # pinned by tests/test_systemgen.py.
        store = self.store()
        for name in STORE_PROGRAMS:
            self.assertIn(name, store, "%s is not in the store" % name)

    def test_the_store_fits_its_capacity(self):
        if not os.path.exists(STORE):
            raise AssertionError("%s missing; build the image first"
                                    % STORE)
        capacity = mapcheck.parse_memory_inc(MEMORY_INC)["KOS_ROMFS_CAPACITY"]
        self.assertEqual(capacity, STORE_CAPACITY)
        self.assertLessEqual(os.path.getsize(STORE), capacity,
                             "the recovery store is over its capacity")


class TestBuildWiring(unittest.TestCase):
    def test_the_runner_is_built_as_a_program(self):
        makefile = read(MAKEFILE)
        self.assertIn("exe_program,hwtest,tests/hwtest", makefile)
        self.assertIn("hwtest.c,STACK=256,STAGE=1", makefile)
        # Validation packs it and the programs its stages run: each is
        # one exe_program line and one store entry.
        system = json.loads(read(SYSTEM))
        for name in STORE_PROGRAMS:
            self.assertIn(name, system["store"])
        # The `hwtest` line needs the EXE on the store, not a boot
        # program: validation boots the shell, which finds it in /system.
        system = json.loads(read(SYSTEM))
        self.assertEqual(system["boot"], "/system/shell.exe")
        self.assertIn("hwtest.exe", system["store"])


class TestSmokeMode(unittest.TestCase):
    """`make smoke-hardware-hwtest` drives the validation lane."""

    def test_the_mode_sends_the_command_and_checks_the_transcript(self):
        text = read(SMOKE)
        self.assertIn('"hwtest"', text)
        self.assertIn('HW_COMMAND = b"hwtest\\r"', text)
        for marker in ("hwtest: begin", "hwtest: xmem+far PASS",
                       "hwtest: namespace+handles PASS", "hwtest: files PASS",
                       "hwtest: timer PASS",
                       "hwtest: files card absent",
                       "hwtest: files card not writable",
                       "hwtest: 4/4 PASS", "hwtest: 4/4 FAIL"):
            self.assertIn(marker, text)
        # The exerciser takes minutes on hardware: the mode carries its
        # own default timeout.
        self.assertIn("HW_TIMEOUT", text)
        self.assertIn("smoke-hardware-hwtest", read(MAKEFILE))



class TestSerialCapture(unittest.TestCase):
    """Drive the capture machines with independent, byte-level echoes."""

    class Link:
        def __init__(self):
            self.sent = bytearray()

        def write(self, payload):
            self.sent.extend(payload)
            return len(payload)

        def flush(self):
            pass

    def test_local_rescue_precedes_the_command_once(self):
        import serial_smoke as smoke
        cmd, link = smoke.HwtestCommand(), self.Link()
        data = smoke.BANNER
        cmd.step(link, data, 1)
        self.assertFalse(link.sent)
        data += smoke.DRIVERS_READY
        for tick in range(30):
            at = len(link.sent)
            cmd.step(link, data, 2 + tick / 10)
            if at:
                data += bytes(link.sent[at:])
            if cmd.done:
                break
        self.assertTrue(cmd.done)
        self.assertEqual(link.sent, b"\x1b\x1b\x1bhwtest\r")

    def test_serial_shell_echo_and_negative_verdict(self):
        import serial_smoke as smoke
        session, link = smoke.ShellSession(), self.Link()
        data = smoke.BANNER + smoke.DRIVERS_READY + b"\r\n/> "
        replies = iter((b"/", b"drivers.man", b"hwtest: 4/4 PASS",
                        b"boot: /system/shell.exe exit 0"))
        for tick in range(200):
            at = len(link.sent)
            session.step(link, data, tick / 10)
            payload = bytes(link.sent[at:])
            if payload == b"\r":
                data += b"\r\n" + next(replies) + b"\r\n/> "
            else:
                data += payload
            if session.done:
                break
        self.assertTrue(session.done)
        self.assertEqual(link.sent, b"pwd\rls /system\rhwtest\rexit\r")
        self.assertTrue(smoke._shell_result(data))
        self.assertFalse(smoke._shell_result(data.replace(b"4/4 PASS", b"4/4 FAIL")))
        self.assertFalse(smoke._shell_result(data[:-3]))

    def test_serial_monitor_requires_paced_launch_and_fresh_row(self):
        import serial_smoke as smoke
        session = smoke.ShellSession(smoke.MONITOR_STEPS)
        link = self.Link()
        boot = smoke.BANNER + smoke.DRIVERS_READY
        data = boot + b"\r\n/system> "
        replies = iter((smoke.MONITOR_BANNER + smoke.MONITOR_PROMPT,
                        smoke.CONSOLE_SERIAL_SYSINFO))
        session.step(link, data, 0)
        link.write = lambda payload: 0
        session.step(link, data, 0.1)
        self.assertEqual(session.outstanding, -1)
        del link.write
        for tick in range(2, 100):
            at = len(link.sent)
            session.step(link, data, tick / 10)
            payload = bytes(link.sent[at:])
            self.assertLessEqual(len(payload), 1)
            data += next(replies) if payload == b"\r" else payload
            if session.done:
                break
        self.assertTrue(session.done)
        self.assertEqual(link.sent, b"monitor\rr\r")
        self.assertTrue(smoke._serial_result(data))
        self.assertFalse(smoke._serial_result(data.replace(b"/system> ", b"")))
        self.assertFalse(smoke._serial_result(smoke.CONSOLE_SERIAL_SYSINFO +
                         data[:-len(smoke.CONSOLE_SERIAL_SYSINFO)]))

    def test_fs_monitor_follows_both_verdicts(self):
        import serial_smoke as smoke
        boot = smoke.BANNER + smoke.DRIVERS_READY
        good = boot + smoke.FS_CHILD_PASS + smoke.FS_IMAGE_PASS
        self.assertTrue(smoke._fs_image_result(good + b"Z80> "))
        self.assertFalse(smoke._fs_image_result(b"Z80> " + good))
        self.assertFalse(smoke._fs_image_result(good + b"PANIC\r\nZ80> "))


if __name__ == "__main__":
    unittest.main()
