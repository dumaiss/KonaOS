#!/usr/bin/env python3
"""KonaOS physical-hardware serial capture and marker-based smoke checker.

Normal mode accepts the early banner and driver-ready line after a quiet window with no fatal
marker, or the stronger serial console/monitor markers. Console-serial mode sends
AA55 host synchronization until banner arrival, then types monitor and r and requires the
fixed system row. Filesystem mode requires child/parent PASS and monitor prompt;
hwtest matches staged verdict/card markers; shell drives its fixed echo-paced
session and checks row/relaunch markers.

The implemented modes are normal, console-serial, fs, hwtest and shell. Both
console-serial and shell send host synchronization. Capture reopens a dropped USB bridge
path while retaining transcript and handshake state; operator reset and correct
image/wiring remain prerequisites. This tool does not flash ROM. See docs/development.md for the operator workflow.

Use --port or KOS_SERIAL_PORT, default 115200 8N1. Return 0 for the selected
transcript predicate, 1 for mismatch/incomplete capture, 2 for missing pyserial or
device/open failure. Marker presence does not independently prove image identity,
full runtime correctness or hardware timing."""

import argparse
import os
import re
import sys
import time

BANNER = (
    b"KonaOS 1.0.0\r\n"
    b"platform: Zephyr-80\r\n"
    b"kernel entry: OK\r\n"
    b"serial: OK\r\n"
)
DRIVERS_READY = b"drivers: ready\r\n"

MONITOR_PROMPT = b"Z80> "
MONITOR_BANNER = b"KonaOS monitor"

DRIVER_FAILURES = (b"drivers: startup failed\r\n",)
# A failed optional boot module prints "<name>: unavailable 0x<code>"; the
# production boot set must be complete, so this is a failure in the
# banner-only contract too.
MODULE_UNAVAILABLE = b": unavailable 0x"

# The card was absent, write-protected or unreadable: the acceptance image
# takes that as a documented outcome rather than a failure.

# --- console-serial variant --------------------------------------------------
CONSOLE_SERIAL_SYSINFO = \
    b"system: abi 06 common E000\r\n"


def _serial_result(data):
    """Require the serial shell, monitor prompt and fresh system row in order."""
    if _production_failure(data):
        return False
    at = 0
    for markers in ((BANNER,), (DRIVERS_READY,), SHELL_PROMPTS,
                    (MONITOR_BANNER,), (MONITOR_PROMPT,), (CONSOLE_SERIAL_SYSINFO,)):
        ends = [data.index(marker, at) + len(marker) for marker in markers
                if marker in data[at:]]
        if not ends:
            return False
        at = min(ends)
    return True


def _production_failure(data):
    """Return whether transcript contains PANIC, console-failure or module-unavailable marker."""
    return (b"PANIC" in data
            or any(marker in data for marker in DRIVER_FAILURES)
            or MODULE_UNAVAILABLE in data)


def _production_strong(data):
    """Return whether all banner/driver/monitor/prompt substrings occur in transcript.

    No general relative ordering/count validation, mutation or I/O."""
    return all(needle in data for needle in
               (BANNER, DRIVERS_READY, MONITOR_BANNER, MONITOR_PROMPT))


def _production_result(data, quiet_elapsed):
    """Return production transcript acceptance for data and quiet_elapsed boolean.

    Reject failure markers first; accept strong console/monitor markers immediately,
    otherwise require BANNER, DRIVERS_READY and elapsed quiet flag. This proves captured
    markers only, not video/HID/whole-system operation. No mutation."""
    if _production_failure(data):
        return False
    if _production_strong(data):
        return True
    return BANNER in data and DRIVERS_READY in data and quiet_elapsed


# Host sync the smoke image waits for before the banner (bench quirk: the
# board's reset line also resets the USB bridge, so the board must not
# print until the host has reopened its port).  Mirrors
# KOS_SMOKE_HOST_SYNC_FIRST/SECOND in platform/zephyr80/public/
# hardware.{h,inc}).
IOC_HOST_SYNC = b"\xaa\x55"


# The filesystem outcome image: the production
# boot path with `/fs` served by the IOC-FAT driver, one SDK outcome
# program and the monitor it hands the console to.  A writable card must
# pass every outcome; a missing or write-protected card must take the
# card-absent branch, keep `/system` usable and still reach the verdict.
FS_IMAGE_PASS = b"fs-selftest: PASS\r\n"
FS_IMAGE_FAIL = b"fs-selftest: FAIL"
FS_IMAGE_ABSENT = b"fs-selftest: card absent: /fs not served"
FS_IMAGE_READONLY = b"fs-selftest: card not writable"
FS_IMAGE_MONITOR = b"Z80> "
FS_CHILD_PASS = b"fs-child: PASS\r\n"


def _fs_image_result(data):
    """Return whether transcript has banner, child PASS, parent PASS and monitor prompt.

    Reject parent/child FAIL and PANIC; do not inspect individual outcome count/order
    beyond marker membership. Borrowed data unchanged; no hardware interaction."""
    if (FS_IMAGE_FAIL in data or b"PANIC" in data or
            b"fs-child: FAIL" in data or FS_CHILD_PASS not in data):
        return False
    return (not _production_failure(data) and BANNER in data and
            DRIVERS_READY in data and FS_IMAGE_PASS in data and
            data.index(FS_CHILD_PASS) < data.index(FS_IMAGE_PASS) <
            data.rfind(FS_IMAGE_MONITOR))


# --- the validation hardware exerciser -----------------------------------------
# `hwtest` at the shell on the local validation image.  The console is the
# local display route. Three ESC bytes transfer input to SERIAL and tee
# output to it. The command then follows the shell echo on this lane.
HW_RESCUE = b"\x1b" * 3
HW_COMMAND = b"hwtest\r"
HW_TIMEOUT = 120.0
HW_BEGIN = b"hwtest: begin\r\n"
HW_STAGES = (b"hwtest: xmem+far PASS\r\n",
             b"hwtest: timer PASS\r\n",
             b"hwtest: namespace+handles PASS\r\n")
HW_FILES_PASS = b"hwtest: files PASS\r\n"
HW_FILES_ABSENT = b"hwtest: files card absent\r\n"
HW_FILES_READONLY = b"hwtest: files card not writable\r\n"
HW_SUMMARY = b"hwtest: 4/4 PASS"
# The card state each line pair reports: the files stage and the note the
# verdict carries.
HW_CARD_STATES = (
    ("present", HW_FILES_PASS, b""),
    ("absent", HW_FILES_ABSENT, b" (card absent)"),
    ("not writable", HW_FILES_READONLY, b" (card not writable)"),
)
HW_FAIL = b"hwtest: 4/4 FAIL"

# The quiet window after the boot banner before the command goes in: the
# shell's launcher, SDK console and poll loop all run behind the
# banner, which the early console prints first.
HW_SETTLE = 1.5


def _hwtest_card(data):
    """Return first matching present/absent/not-writable card state, or None.

    Borrow data bytes; require begin, all fixed stage markers, files line and matching
    summary suffix. No marker-order proof; generic FAIL/PANIC rejection is caller-owned."""
    if HW_BEGIN not in data:
        return None
    for state, files_line, note in HW_CARD_STATES:
        if (files_line in data and
                HW_SUMMARY + note + b"\r\n" in data and
                all(marker in data for marker in HW_STAGES)):
            return state
    return None


def _hwtest_result(data):
    """Return false on HW_FAIL/PANIC/any ' FAIL', else whether card transcript matches."""
    if HW_FAIL in data or b"PANIC" in data or b" FAIL" in data:
        return False
    return _hwtest_card(data) is not None


# --- the diagnostic console-serial image's shell ---------------------------------
# `make console-serial-selftest` builds the diagnostic driver set with the
# SERIAL console: the shell is the boot program there, so its prompt, the
# typed lines and everything it prints are on this lane.  The session the
# owner checklist uses is typed here; `hwtest` is the store's exerciser,
# which mirrors its own lines to this lane too.
SHELL_IMAGE = ("build-console-serial-selftest/"
               "konaos-console-serial-selftest.bin")
SHELL_PROMPTS = (b"\r\n/> ", b"\r\n/system> ")
SHELL_PROMPT_MARK = b"> "
SHELL_EXIT = b"boot: /system/shell.exe exit 0\r\n"
SHELL_TIMEOUT = 120.0
# One row per typed line: the line and the rows that answer it.  A card
# decides the prompt (`/`) and `pwd`'s answer; no card keeps the shell in
# `/system`, and the exerciser reports `(card absent)` beside `PASS`.
SHELL_STEPS = (
    ("pwd", (b"\r\n/\r\n", b"\r\n/system\r\n")),
    ("ls /system", (b"drivers.man",)),
    ("hwtest", (b"hwtest: 4/4 PASS", b"hwtest: 4/4 FAIL")),
    ("exit", (SHELL_EXIT,)),
)


MONITOR_STEPS = (("monitor", (MONITOR_PROMPT,)),
                 ("r", (CONSOLE_SERIAL_SYSINFO,)))


def _shell_result(data):
    """Return whether captured shell session marker requirements hold.

    Reject PANIC/command-not-found, require exit and a later prompt mark, banner/
    drivers and a successful exerciser result. FAIL ends the row wait but
    disqualifies the complete transcript."""
    if (_production_failure(data) or b"command not found" in data or
            b" FAIL" in data or HW_SUMMARY not in data):
        return False
    if data.rfind(SHELL_EXIT) < 0:
        return False
    # The restarted shell prints a fresh prompt behind the relaunch line.
    if not any(prompt in data[data.rindex(SHELL_EXIT):] for prompt in SHELL_PROMPTS):
        return False
    return (BANNER in data and DRIVERS_READY in data and
            all(any(row in data for row in rows)
                for _line, rows in SHELL_STEPS))


class ShellSession:
    """Mutable echo-paced shell-session driver borrowing links/transcripts per step.

    index selects self.steps; state is WAIT_PROMPT/TYPING/WAIT_ROW/DONE. next and
    outstanding track byte indices; mark delimits fresh echo/row data. deadline,
    row_at use caller monotonic seconds; restarts limits line retries. Constructor
    owns no link and DONE can mean completion or exhausted retries. No concurrency
    protection. Writes may fail silently and repeated bytes/commands are possible."""

    ECHO_DEADLINE = 1.0
    PACE = 0.02
    ROW_DEADLINE = 90.0
    RESTARTS = 3

    WAIT_PROMPT = 0
    TYPING = 1
    WAIT_ROW = 2
    DONE = 3

    def __init__(self, steps=SHELL_STEPS):
        """Initialize first-step wait/pacing/retry state; no link/file effects."""
        self.steps = steps
        self.index = 0
        self.state = self.WAIT_PROMPT if self.steps else self.DONE
        self.next = 0
        self.outstanding = -1
        self.mark = 0
        self.deadline = 0.0
        self.restarts = 0
        self.row_at = 0.0

    @property
    def done(self):
        """Return whether state is DONE, including exhausted retry paths."""
        return self.state == self.DONE

    def _line(self):
        """Return current configured command text; invalid index raises IndexError."""
        return self.steps[self.index][0]

    def _write(self, link, payload, data, now):
        """Write/flush payload to borrowed link and mark expected echo after success.

        data is current transcript for its byte length; now is monotonic seconds. Catch
        all Exception and reject short writes without updating state.
        Return a success flag; on success capture next/mark/deadline. No link closure."""
        try:
            if link.write(payload) != len(payload):
                return False
            link.flush()
        except Exception:
            return False
        self.outstanding = self.next
        self.mark = len(data)
        self.deadline = now + self.ECHO_DEADLINE
        return True

    def _begin(self, now, restarts):
        """Reset current line's typing state using now seconds and restarts count.

        Set pacing/row deadlines and TYPING, without changing step index or sending bytes."""
        self.next = 0
        self.outstanding = -1
        self.deadline = now + self.PACE
        self.restarts = restarts
        self.flushed = False
        self.row_at = now + self.ROW_DEADLINE
        self.state = self.TYPING

    def step(self, link, data, now):
        """Advance echo-paced session using borrowed link,data and monotonic now seconds.

        Return action note string or None; mutate session state and possibly write/flush.
        No link ownership transfer; _write suppresses write errors. Data must accumulate
        from same capture so saved mark indices remain meaningful.
        Algorithm:
            Gate initial typing on a known prompt. In WAIT_ROW, accept a fresh configured
            response or bound retries on timeout. During typing pace each byte, search
            fresh transcript for its echo, then advance or retry after echo deadline.
            Restart paths flush CR and wait for a row; DONE includes timeout exhaustion.
            No transcript rollback, ordered echo proof beyond byte membership or guaranteed
            command execution. Errors outside _write propagate with partial state."""
        # Phase 1: Gate completion and initial prompt before writing anything.
        if self.state == self.DONE:
            return None
        if self.state == self.WAIT_PROMPT:
            if any(prompt in data for prompt in SHELL_PROMPTS):
                self._begin(now, 0)
                return "the prompt arrived; typing %r" % self._line()
            return None
        # Phase 2: Require a fresh step row or restart under bounded deadlines.
        if self.state == self.WAIT_ROW:
            if any(row in data[self.mark:]
                   for row in self.steps[self.index][1]):
                self.index += 1
                if self.index >= len(self.steps):
                    self.state = self.DONE
                    return "the session completed"
                self._begin(now, 0)
                return None
            if now >= self.row_at:
                if self.restarts >= self.RESTARTS:
                    self.state = self.DONE
                    return ("%r was typed %d times and no row arrived"
                            % (self._line(), self.restarts + 1))
                self.row_at = now + self.ROW_DEADLINE
                self.restarts += 1
                self._begin(now, self.restarts)
                self.deadline = now
                return "no row followed %r: retyping the line" % self._line()
            return None
        # Phase 3: Pace one byte and advance only after fresh echo membership.
        line = self._line().encode("ascii")
        if self.outstanding < 0:
            if now < self.deadline:
                return None
            if self.next == 0 and self.restarts != 0 and not self.flushed:
                if not self._write(link, b"\r", data, now):
                    return None
                self.flushed = True
                self.outstanding = -1
                self.deadline = now + self.PACE
                return "flushed a partial line before retyping it"
            if not self._write(link, line[self.next:self.next + 1], data, now):
                return None
            if self.next == 0:
                return "typed %r at the shell prompt" % self._line()
            return None
        if line[self.outstanding] in data[self.mark:]:
            if self.outstanding + 1 == len(line):
                if not self._write(link, b"\r", data, now):
                    return None
            self.next = self.outstanding + 1
            self.outstanding = -1
            self.deadline = now + self.PACE
            if self.next >= len(line):
                self.state = self.WAIT_ROW
                self.row_at = now + self.ROW_DEADLINE
                self.mark = len(data)
                return "the line was accepted"
            return None
        if now >= self.deadline:
            self.outstanding = -1
            self.deadline = now + self.PACE
            return "byte %d was not echoed: sending it again" % self.next
        return None


class HwtestCommand:
    """Mutable paced HW_COMMAND echo/restart state, without owning a serial link.

    next/outstanding/mark track byte and transcript indices; deadline/ack_at are
    caller monotonic seconds; restarts is bounded. done means all command bytes
    echoed, not successful hardware stages; gave_up ends retry attempts. Constructor
    starts fresh. Write exceptions are suppressed; no guarantee prevents duplicate
    bytes or garbled command execution."""

    ECHO_DEADLINE = 1.0
    PACE = 0.02
    BEGIN_DEADLINE = 8.0
    RESTARTS = 4

    def __init__(self):
        """Initialize command-byte,echo/deadline/retry and completion flags; no I/O."""
        self.next = 0          # index of the byte to send next
        self.outstanding = -1  # index that is waiting for its echo
        self.mark = 0          # `data` offset when it was written
        self.deadline = 0.0
        self.ack_at = 0.0
        self.restarts = 0
        self.done = False
        self.gave_up = False
        self.rescued = False
        self.flushed = False

    def _write(self, link, payload, data_len, now):
        """Write/flush payload and capture echo state using data_len/now after success.

        Borrow link; suppress Exception and reject short writes. Partial bytes can precede
        failure with no state update. Return None; caller retains close ownership."""
        try:
            if link.write(payload) != len(payload):
                return
            link.flush()
        except Exception:
            return
        self.outstanding = self.next
        self.mark = data_len
        self.deadline = now + self.ECHO_DEADLINE

    def _restart(self):
        """Reset byte/echo/ack state and increment restarts; retain gave_up and transcript."""
        self.next = 0
        self.outstanding = -1
        self.done = False
        self.deadline = 0.0
        self.ack_at = 0.0
        self.restarts += 1
        self.flushed = False

    def step(self, link, data, now):
        """Return action note or None while advancing HW_COMMAND handshake.

        Borrow link/data; now is monotonic seconds. Once echoed, wait for HW_BEGIN or
        bounded begin timeout/restarts. Otherwise pace/send bytes and accept matching
        byte anywhere after mark as echo; retry on deadline. A restart flushes CR while
        next remains zero, so repeated flushes can occur until other state changes.
        Mutates state/writes link, suppressing _write errors; no hardware stage proof."""
        if self.gave_up:
            return None
        if not self.rescued:
            if DRIVERS_READY not in data:
                return None
            self._write(link, HW_RESCUE, len(data), now)
            if self.outstanding == 0:
                self.rescued = True
                self.outstanding = -1
                self.deadline = now + self.PACE
                return "requested SERIAL input at the local shell"
            return None
        if self.done:
            if HW_BEGIN in data or now < self.ack_at + self.BEGIN_DEADLINE:
                return None
            if self.restarts >= self.RESTARTS:
                self.gave_up = True
                return ("the command was echoed %d times but no stage line "
                        "followed" % self.restarts)
            self._restart()
            return ("no stage line followed the acknowledged command: "
                    "restarting it")
        if self.outstanding < 0:
            if now < self.deadline:
                return None  # pacing (or the flush CR before a restart)
            if self.next == 0 and self.restarts != 0 and not self.flushed:
                self._write(link, b"\r", len(data), now)
                if self.outstanding < 0:
                    return None
                self.flushed = True
                self.outstanding = -1
                self.deadline = now + self.PACE
                return "flushed a partial line before restarting"
            self._write(link, HW_COMMAND[self.next:self.next + 1], len(data),
                        now)
            if self.next == 0:
                return "typed %r at the shell prompt" % HW_COMMAND
            return None
        if HW_COMMAND[self.outstanding] in data[self.mark:]:
            self.next = self.outstanding + 1
            self.outstanding = -1
            self.deadline = now + self.PACE
            if self.next >= len(HW_COMMAND):
                self.done = True
                self.ack_at = now
                return "the shell acknowledged the command"
            return None
        if now >= self.deadline:
            self.outstanding = -1
            self.deadline = now + self.PACE
            return "byte %d was not echoed: sending it again" % self.next
        return None


def _hwtest_complete(data):
    """Return whether matching card verdict or HW_FAIL marker occurs; PANIC alone is not complete."""
    return _hwtest_card(data) is not None or HW_FAIL in data


def main(argv):
    """Capture/drive selected serial smoke mode for argv excluding program name.

    Return 2 for missing pyserial/device/open, 1 for incomplete/mismatched transcript,
    0 for mode predicate acceptance. Argparse exits 2; environment numeric conversion
    and unexpected I/O/type errors propagate. Requires physical setup/operator reset;
    no ROM flashing or standalone hardware certification occurs.
    Algorithm:
        Parse mode/timeouts and open raw 8N1 link. Capture until deadline/mode break,
        reopening dropped bridge paths while retaining transcript. Send host sync in shell
        and console-serial modes; drive monitor query, shell or exerciser handshakes as
        selected. Close current link best effort in finally, print raw transcript,
        then evaluate predicates and report card/mismatch hints. Echo/write failures
        are partly ignored and captured bytes are unbounded for the time window.
    Side effects:
        Opens/reads/writes device, sleeps and prints stdout/stderr; reconnect does not
        reset session/transcript. No file outputs or automatic hardware acceptance
        record. Some preserved diagnostic strings describe monitor-era expectations;
        docs/development.md owns current operator workflow."""
    # Phase 1: Resolve CLI/environment settings and open the selected device.
    parser = argparse.ArgumentParser(description="KonaOS serial smoke check")
    parser.add_argument("--port", default=os.environ.get("KOS_SERIAL_PORT", ""))
    parser.add_argument(
        "--baud", type=int, default=int(os.environ.get("KOS_SERIAL_BAUD", "115200"))
    )
    parser.add_argument("--mode", choices=("normal",
                                           "console-serial",
                                           "fs", "hwtest", "shell"),
                        default="normal")
    parser.add_argument(
        "--timeout", type=float, default=None,
        help="capture window in seconds (default: KOS_SERIAL_TIMEOUT, else "
             "15, or %g for hwtest, which runs the whole exerciser)"
             % HW_TIMEOUT
    )
    parser.add_argument(
        "--quiet", type=float,
        default=float(os.environ.get("KOS_SERIAL_QUIET", "5")),
        help="normal mode: quiet window after the banner before a "
             "banner-only PASS (default 5s)")
    args = parser.parse_args(argv)

    if args.timeout is None:
        env_timeout = os.environ.get("KOS_SERIAL_TIMEOUT", "")
        if env_timeout:
            args.timeout = float(env_timeout)
        else:
            args.timeout = (HW_TIMEOUT if args.mode == "hwtest"
                            else SHELL_TIMEOUT if args.mode == "shell"
                            else 15.0)

    if not args.port:
        print(
            "serial_smoke: no serial device given; use --port or KOS_SERIAL_PORT",
            file=sys.stderr,
        )
        return 2

    try:
        import serial
    except ImportError:
        print("serial_smoke: pyserial is not installed (pip install pyserial)",
              file=sys.stderr)
        return 2

    def _open_link():
        """Open serial.Serial from captured port/baud with 8N1 and 0.2-second read timeout.

        Return owned link for main to close; serial exceptions propagate. No input flush
        or flow-control/write-timeout override is configured."""
        return serial.Serial(
            port=args.port,
            baudrate=args.baud,
            bytesize=serial.EIGHTBITS,
            parity=serial.PARITY_NONE,
            stopbits=serial.STOPBITS_ONE,
            timeout=0.2,
        )

    try:
        link = _open_link()
    except serial.SerialException as exc:
        print("serial_smoke: cannot open %s: %s" % (args.port, exc), file=sys.stderr)
        return 2

    print("serial_smoke: listening on %s at %d 8N1 (mode=%s, timeout=%gs)"
          % (args.port, args.baud, args.mode, args.timeout))
    if args.mode == "console-serial":
        print("serial_smoke: mode console-serial checks the console-serial "
              "variant boot log; power-cycle the board or press RESET now "
              "so the boot is captured; the image waits for the host sync "
              "sequence")
        print("serial_smoke: the dynamic console is the serial lane here; "
              "this tool types 'monitor', then 'r' and requires the "
              "monitor's system row on the same lane")
    if args.mode == "fs":
        print("serial_smoke: mode fs checks the filesystem outcome image "
              "log; power-cycle the board or press RESET now so the boot "
              "is captured; with a writable card every outcome line and "
              "the fs-selftest: PASS verdict must appear")
    if args.mode == "shell":
        print("serial_smoke: mode shell checks the diagnostic console-serial "
              "image's shell (%s); power-cycle the board or press RESET "
              "now so the boot is captured; the tool waits for the prompt "
              "and then types 'pwd', 'ls /system', 'hwtest' and 'exit', "
              "reading each row, the exerciser's verdict, the launcher's "
              "relaunch line and the prompt that follows it" % SHELL_IMAGE)
        print("serial_smoke: operator step: run this twice - once with a "
              "FAT card inserted and once without it; the prompt and "
              "`pwd` name the root in use, and the exerciser reports the "
              "card state")
    if args.mode == "hwtest":
        print("serial_smoke: mode hwtest checks the local validation image's "
              "feature exerciser; power-cycle the board or press RESET "
              "now so the boot is captured; the tool then types 'hwtest' "
              "at the shell after requesting SERIAL input with three "
              "ESC bytes and reads the stage lines and the "
              "verdict")
        print("serial_smoke: operator step: run this twice - once with a "
              "FAT card inserted and once without it; the files line and "
              "the verdict carry the card state, and with no card the "
              "expected result is 'card absent'")
    # Phase 2: Establish capture/session state before reconnectable I/O loop.
    deadline = time.monotonic() + args.timeout
    data = b""
    bridge_drops = 0
    host_sync_at = 0.0
    normal_banner_at = 0.0
    hwtest_cmd = HwtestCommand()
    hwtest_idle_at = 0.0
    shell_session = ShellSession(MONITOR_STEPS if args.mode == "console-serial"
                                 else SHELL_STEPS)
    shell_idle_at = 0.0
    try:
        # Phase 3: Capture with mode-specific sync, handshakes and completion markers.
        while time.monotonic() < deadline:
            if link is None:
                # The board's reset line can reset the USB bridge itself
                # (observed on this bench): the TTY drops off the bus while
                # the bridge's UART keeps receiving into its buffer.  Reopen
                # the same device path and keep capturing; bytes that
                # arrived while USB re-enumerated are delivered on reopen.
                try:
                    link = _open_link()
                except (serial.SerialException, OSError):
                    time.sleep(0.2)
                    continue
                print("serial_smoke: %s is back (drop %d); still capturing"
                      % (args.port, bridge_drops))
                host_sync_at = 0.0
            if (args.mode in ("console-serial", "shell") and
                    BANNER not in data and
                    time.monotonic() >= host_sync_at):
                # The smoke image holds the banner for this sequence; keep
                # sending until the boot log actually arrives.  The board
                # discards bytes that do not complete the sequence, and a
                # board already past its gate may echo stray bytes (e.g.
                # the monitor echoing input), so "any byte received" must
                # not stop the nudging.
                host_sync_at = time.monotonic() + 1.0
                try:
                    link.write(IOC_HOST_SYNC)
                    link.flush()
                except (serial.SerialException, OSError):
                    pass  # the read below notices a dropped link
            try:
                chunk = link.read(256)
            except (serial.SerialException, OSError) as exc:
                bridge_drops += 1
                print("serial_smoke: %s dropped (%s); waiting for it to "
                      "re-enumerate" % (args.port, exc))
                try:
                    link.close()
                except Exception:
                    pass
                link = None
                continue
            if chunk:
                data += chunk
                if args.mode == "fs":
                    # Read past the verdict: the monitor prompt is part of
                    # the contract for this image.
                    if _fs_image_result(data) or FS_IMAGE_FAIL in data or \
                            b"fs-child: FAIL" in data:
                        break
                elif args.mode == "console-serial":
                    if _serial_result(data):
                        break
                elif args.mode == "hwtest":
                    if _hwtest_complete(data):
                        break
                elif args.mode == "shell":
                    if shell_session.done and (_shell_result(data) or HW_FAIL in data):
                        break
            if args.mode in ("shell", "console-serial") and link is not None:
                # The shell starts printing behind the driver startup
                # line; the prompt it prints is the session's gate.
                if BANNER in data:
                    now = time.monotonic()
                    if shell_idle_at == 0.0:
                        shell_idle_at = now + HW_SETTLE
                        print("serial_smoke: boot captured; driving the "
                              "shell session once the lane is quiet")
                    if (now >= shell_idle_at and not shell_session.done and
                            not _shell_result(data)):
                        note = shell_session.step(link, data, now)
                        if note:
                            print("serial_smoke: " + note)
            if args.mode == "hwtest" and link is not None:
                # The exerciser's command handshake starts once the boot
                # banner is complete and the lane has been quiet: the
                # shell reaches its input loop after driver initialization.
                if BANNER in data:
                    now = time.monotonic()
                    if hwtest_idle_at == 0.0:
                        hwtest_idle_at = now + HW_SETTLE
                        print("serial_smoke: boot captured; typing the "
                              "command in over the lane once it is quiet")
                    if now >= hwtest_idle_at:
                        note = hwtest_cmd.step(link, data, now)
                        if note:
                            print("serial_smoke: " + note)
            if args.mode == "normal":
                # Startup must finish before the quiet interval begins.
                if BANNER in data and DRIVERS_READY in data and normal_banner_at == 0.0:
                    normal_banner_at = time.monotonic()
                if _production_failure(data) or _production_strong(data):
                    break
                if normal_banner_at != 0.0 and (
                        time.monotonic() - normal_banner_at >= args.quiet):
                    break
    finally:
        if link is not None:
            try:
                link.close()
            except Exception:
                pass

    # Phase 4: Publish transcript after best-effort close, then judge mode predicates.
    print("serial_smoke: captured %d bytes (%d USB bridge drop(s) during "
          "capture)" % (len(data), bridge_drops))
    print("serial_smoke: transcript follows")
    sys.stdout.buffer.write(data + (b"" if data.endswith(b"\n") else b"\n"))

    if args.mode == "normal":
        quiet_elapsed = (normal_banner_at != 0.0 and
                         time.monotonic() - normal_banner_at >= args.quiet) \
            or _production_strong(data) or _production_failure(data)
        ok = _production_result(data, quiet_elapsed)
        expected = ("the banner, drivers: ready and a quiet %gs interval "
                    "without startup errors or a panic" % args.quiet)
        if ok and not _production_strong(data):
            print("serial_smoke: startup PASS")
            print("serial_smoke: operator step: confirm the V9958 shell "
                  "prompt and type pwd on the keyboard")
    elif args.mode == "fs":
        ok = _fs_image_result(data)
        expected = ("the banner, one OK line per outcome (the /fs create, "
                    "write, read, seek, enumerate, mkdir, unlink and rename "
                    "checks, the /system read and the nested exec), the "
                    "child's 'fs-child: PASS' with its leaked handles "
                    "released, 'fs-selftest: PASS' with the exact check "
                    "count, and then the monitor prompt 'Z80> ' on the same "
                    "SIO console - with a writable FAT card and no "
                    "card-absent diagnostic")
    elif args.mode == "console-serial":
        ok = _serial_result(data)
        expected = ("the banner, 'drivers: ready', the monitor banner "
                    "and the 'Z80> ' prompt, and the monitor's system row "
                    "for the typed 'r' - all on the serial lane (the "
                    "console-serial variant routes standard input and output to SERIAL)")
    elif args.mode == "shell":
        ok = _shell_result(data)
        expected = ("the boot banner, 'drivers: ready', the shell's "
                    "prompt, the 'pwd' row (the root in use), the "
                    "'ls /system' listing, 'hwtest: 4/4 PASS' with the card "
                    "note that matches the drive, 'boot: /system/shell.exe "
                    "exit 0' and the prompt the restarted shell prints "
                    "after it - run it once with a card and once without")
    elif args.mode == "hwtest":
        ok = _hwtest_result(data)
        expected = ("the boot banner, the echoed command, and the "
                    "exerciser's transcript on this lane: 'hwtest: begin', "
                    "'hwtest: xmem+far PASS', the files stage line (PASS, "
                    "'card absent' or 'card not writable'), "
                    "'hwtest: timer PASS', 'hwtest: namespace+handles PASS' "
                    "and 'hwtest: 4/4 PASS' with the card note that matches "
                    "the files line - run it once with a card and once "
                    "without")

    # Phase 5: Report card/mismatch facts and return the observed verdict.
    _root_observation(args.mode, data)
    if not ok:
        _explain_wrong_image(args.mode, data)
        print("serial_smoke: FAIL - %s was not observed (timeout %gs)"
              % (expected, args.timeout), file=sys.stderr)
        return 1
    print("serial_smoke: OK (%s)" % expected)
    if bridge_drops:
        print("serial_smoke: note: the USB bridge dropped %d time(s) during "
              "this capture; the transcript above was reassembled across "
              "the reconnect(s)" % bridge_drops)
    return 0


def _root_observation(mode, data):
    """Print card-state notes from borrowed mode/transcript; return None.

    Absent/read-only filesystem markers apply in any mode; hwtest card matching only
    for hwtest mode. No device access or transcript mutation; report stream may fail."""
    if FS_IMAGE_ABSENT in data or FS_IMAGE_READONLY in data:
        print("serial_smoke: note: /fs is not served (no card, or a "
              "write-protected one); this image reports that as an "
              "expected outcome")
    state = _hwtest_card(data) if mode == "hwtest" else None
    if state is not None:
        print("serial_smoke: note: the exerciser reports card state '%s'"
              % state)


def _explain_wrong_image(mode, data):
    """Print mode-specific stderr hints from borrowed transcript; return None.

    Algorithm:
        Select normal/fs/console-serial/hwtest branch, then choose first matching
        failure/incomplete marker hint. Shell has no branch. Messages are heuristic
        guidance, not proof of image identity or current monitor behavior. No device
        actions/transcript mutation; preserved diagnostic text remains unchanged."""
    # Phase 1: Choose mode's marker vocabulary before issuing any hint.
    if mode == "normal":
        if b"PANIC" in data or any(marker in data
                                   for marker in DRIVER_FAILURES):
            print("serial_smoke: hint: the production boot reported a "
                  "panic or a driver failure (see the marker in the "
                  "transcript above)", file=sys.stderr)
        elif BANNER in data and DRIVERS_READY not in data:
            print("serial_smoke: hint: missing driver startup confirmation",
                  file=sys.stderr)
        elif not BANNER in data:
            print("serial_smoke: hint: no boot log was captured.  Start "
                  "this tool first, then power-cycle the board or press "
                  "RESET while it waits, and rerun", file=sys.stderr)
    elif mode == "fs":
        if FS_IMAGE_FAIL in data:
            print("serial_smoke: hint: an outcome failed on a mounted card; "
                  "record the FAIL label and the card state in the "
                  "package record", file=sys.stderr)
        elif FS_IMAGE_ABSENT in data or FS_IMAGE_READONLY in data:
            print("serial_smoke: hint: /fs is not served, so this image took "
                  "its card-absent branch; the mounted-card gate needs a "
                  "writable FAT card inserted", file=sys.stderr)
        elif b"fs-child: FAIL" in data:
            print("serial_smoke: hint: the nested-exec child failed; the "
                  "tail, the child's own stdout or its exit status did not "
                  "survive the exec", file=sys.stderr)
        elif BANNER not in data:
            print("serial_smoke: hint: no boot log was captured.  Start "
                  "this tool first, then power-cycle the board or press "
                  "RESET while it waits, and rerun", file=sys.stderr)
    # Phase 2: Distinguish missing capture from incomplete serial-console markers.
    elif mode == "console-serial":
        if not BANNER in data:
            print("serial_smoke: hint: no boot log was captured.  This "
                  "image waits for the host sync sequence before the "
                  "banner; start this tool first, then power-cycle the "
                  "board or press RESET while it waits, and rerun",
                  file=sys.stderr)
        else:
            print("serial_smoke: hint: the serial-console transcript is "
                  "incomplete; the last marker above shows how far the "
                  "boot got.  The dynamic console must answer on this "
                  "lane: check the driver startup line and the monitor "
                  "prompt above", file=sys.stderr)
    # Phase 3: Separate boot/command/stage/verdict omissions for the exerciser.
    elif mode == "hwtest":
        if b"PANIC" in data or any(m in data for m in DRIVER_FAILURES):
            print("serial_smoke: hint: the validation boot reported a "
                  "panic or an unbound console (see the marker above)",
                  file=sys.stderr)
        elif HW_FAIL in data or b" FAIL" in data:
            print("serial_smoke: hint: an exerciser stage failed; the "
                  "stage line above names it (a stage program reports its "
                  "own FAIL lines on the console, i.e. the V9958 "
                  "display)", file=sys.stderr)
        elif BANNER not in data:
            print("serial_smoke: hint: no boot log was captured.  Start "
                  "this tool first, then power-cycle the board or press "
                  "RESET while it waits, and rerun", file=sys.stderr)
        elif HW_BEGIN not in data:
            print("serial_smoke: hint: no exerciser stage followed the "
                  "SERIAL rescue and command. Confirm local shell startup, "
                  "the three ESC bytes and /system/hwtest.exe", file=sys.stderr)
        else:
            print("serial_smoke: hint: the exerciser started but its "
                  "verdict did not arrive inside the window; raise "
                  "--timeout, and check the console (V9958) for the stage "
                  "programs' own outcome lines", file=sys.stderr)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
