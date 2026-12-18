#!/usr/bin/env python3
"""Namespace and channel acceptance replay.

Boots build-ns-selftest/konaos-ns-selftest.bin -- the production boot
path with the namespace objects linked in at the placement production will
use, the DEVICE publication table built by the host from the five driver
containers, the IOC peer serving a card, and the client booting as
/system/ns.exe -- and checks the recorded transcript:

* the startup block reports two standard channels before any bind, and
  `bind` on the host-built table reports the protocol type the manifest
  declares (SERIAL, INPUT, VIDEO, CONSOLE) while a grouping name refuses
  with KOS_EISDIR;
* an RST 20h channel call on a bound handle reaches the publishing
  endpoint (the synthetic publisher's deterministic answers, its caller
  identity and object id);
* the channel matrix: an out-of-range, a released, a stale and a foreign
  handle are refused; a released row is rebound under a new generation;
  all 24 rows fill and the next bind reports -KOS_EMFILE, and an exclusive
  bind refused by the full table reaches no ACQUIRE or RELEASE; the last
  channel naming an object releases it while a shared one does not; an
  exclusive bind acquires the device, is refused only by another exclusive
  holder, coexists with ordinary channels both ways and releases its hold
  on unbind;
* NOTIFY subscribes through the channel row, and releasing a subscribed
  channel unsubscribes it at the endpoint;
* the `/system` FILE endpoint reads, seeks and reports metadata over
  channel calls, refuses a write with KOS_EROFS, and NS_OP answers STAT
  and refuses mutations;
* `ns_enum` pages `/`, `/dev` and `/system` with its cookie, and the
  `/system` names and sizes match the packed image;
* `chdir`/`getcwd` traverse the namespace through provider validation;
* exec loads the child from ROMFS; the child gets its own two standard
  channels, inherits the parent's CWD, cannot call, unbind or subscribe
  through the parent's handles, makes its own RST 20h call (the provider
  sees the child's identity), and its exit releases its rows and
  unsubscribes the object it shares with the parent, which can then
  subscribe it; the launcher then continues the parent, which calls its
  channels again;
* the synthetic publisher's C endpoint (a generated shim around a body
  that loads IY) leaves the client's IX and IY as they were, and its
  kos_copy_in/out and kos_borrow move the client's INOUT buffer;
* `/fs` on the IOC peer's card: NS_OP MKDIR, STAT, RENAME and RMDIR; a
  FILE instance closes on unbind, on the exit of a child that leaked its
  channel and after exec loads a program from `/fs` (each loop runs six
  rounds, past IOC-FAT's four file instances);
* the client's own verdict line reports every check, and the launcher
  reports a zero exit status.

The named build artifacts are required prerequisites.
"""

import os
import re
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(ROOT, "tools"))

from replay import STEP_LIMIT, Replay  # noqa: E402
from z80sim import IocCommandPeer  # noqa: E402
import romfspack  # noqa: E402

IMAGE_SUBDIR = "build-ns-selftest"
IMAGE_NAME = "konaos-ns-selftest.bin"

SELFTEST_OK = "ns selftest: OK\r\n"
SELFTEST_FAIL = "ns selftest: FAIL\r\n"
PANIC = "PANIC"

# The transcript the client, the child and the loader produce, in order.
# Handles are channel tags (generation << 5 | row); the first process's
# standard channels are rows 0 and 1 in their first generation.
TRANSCRIPT = [
    "KonaOS 0.0\r\n",
    "platform: Zephyr-80\r\n",
    "kernel entry: OK\r\n",
    "serial: OK\r\n",
    "ns: probe\r\n",
    "ns: standard handles 0020 0021\r\n",
    "ns: /dev/console -> 6\r\n",
    "ns: /dev/input/keyboard -> 4\r\n",
    "ns: /dev/video -> 2\r\n",
    "ns: call /dev/video whoami -> 4E53 object 2\r\n",
    "ns: call ping -> 4E53 1234\r\n",
    "ns: /dev/serial/0 -> 1\r\n",
    "ns: channels 22 bound, refuse -23\r\n",
    "ns: stale ",
    "ns: exclusive ",
    "ns: notify -> 0 object 2\r\n",
    "ns: file read 24, first sio.mod\r\n",
    "ns: file size 120\r\n",
    "ns: stat /system/ns.exe -> 0 type 1\r\n",
    "ns: /dev entry serial type 0 container\r\n",
    "ns: /dev entry console type 6\r\n",
    "ns: /dev entry ioc type 5\r\n",
    "ns: /dev entry rtclock type 5\r\n",
    "ns: /dev entry input type 0 container\r\n",
    "ns: /dev entry video type 2\r\n",
    "ns: /dev entry nsc type 4\r\n",
    "ns: /system entry sio.mod\r\n",
    "ns: /system entry console-serial.mod\r\n",
    "ns: /system entry ioc.mod\r\n",
    "ns: /system entry iocfat.mod\r\n",
    "ns: /system entry nsdev.mod\r\n",
    "ns: /system entry drivers.man\r\n",
    "ns: /system entry monitor.exe\r\n",
    "ns: /system entry ns.exe\r\n",
    "ns: /system entry nschild.exe\r\n",
    "ns: /system entries 9\r\n",
    "ns: cwd /system\r\n",
    "ns: cwd /dev\r\n",
    "nschild: start\r\n",
    "nschild: standard handles ",
    "nschild: cwd /dev\r\n",
    "nschild: cwd /system\r\n",
    "nschild: parent channel refused\r\n",
    "nschild: /dev/video caller ",
    "nschild: OK\r\n",
    "ns: exec /system/nschild.exe -> 0\r\n",
    "ns: child exit releases 0 unsubscribes 1\r\n",
    "ns: notify after child -> 0\r\n",
    # The C endpoint: the caller's IY (an IN word of 4 bytes) survived a
    # body that loads IY; the copy and the borrow moved the INOUT bytes.
    "ns: c endpoint iy 4004\r\n",
    "ns: c endpoint copy 36\r\n",
    "ns: c endpoint borrow 44\r\n",
    "ns: c endpoint keep 60\r\n",
    "ns: c endpoint nest 60\r\n",
    # /fs on the card peer: each loop runs past IOC-FAT's four instances.
    "ns: fs unbind rounds 6\r\n",
    "ns: fs exit rounds 6\r\n",
    "ns: fs exec rounds 6\r\n",
]

# The namespace owns `/` from the first instruction, so no boot line
# reports a mount outcome.
MOUNT_LINE = "vfs: "

# /system/drivers.man: one 24-byte record per loaded image, load order
# (SIO, the serial console, IOC, IOC-FAT, the synthetic publisher).
MAN_RECORD = 24
MAN_SIZE = MAN_RECORD * 5


# The launcher's line when the client - the image's boot program - exits
# with its verdict: the monitor follows it (the acceptance policy).
EXIT_LINE = b"boot: /system/ns.exe exit 0\r\n"


class NsSelftestReplay(Replay, unittest.TestCase):
    IMAGE_SUBDIR = IMAGE_SUBDIR
    IMAGE_NAME = IMAGE_NAME

    def setUp(self):
        self.load_image()

    def boot(self, limit=STEP_LIMIT):
        """Boot until the launcher reports the client's exit status (the
        verdict line arrives before it)."""
        z = self.make_cpu()
        # The IOC peer serves IOC-FAT's card for the /fs checks.
        peer = IocCommandPeer()
        z.hid = peer
        z.ioc_peer = peer
        z.peer = peer
        self.start_kernel(z)
        self.run_until(z, stops=[EXIT_LINE], limit=limit)
        return z

    def test_boot_transcript_and_verdict(self):
        z = self.boot()
        sio = z.sio_tx.decode("ascii", "replace")

        position = 0
        for line in TRANSCRIPT:
            found = sio.find(line, position)
            self.assertGreaterEqual(found, 0,
                                    "missing or out of order: %r in\n%s"
                                    % (line, sio))
            position = found + len(line)

        self.assertNotIn(MOUNT_LINE, sio)
        self.assertIn(SELFTEST_OK, sio)
        self.assertNotIn(SELFTEST_FAIL, sio)
        self.assertNotIn("FAIL", sio)
        self.assertNotIn(PANIC, sio)
        # Every check the client planned passed, and the monitor reports
        # the client's own exit status.
        match = re.search(r"ns: (\d+)/(\d+) checks\r\n", sio)
        self.assertIsNotNone(match, sio)
        passed, total = int(match.group(1)), int(match.group(2))
        self.assertEqual(passed, total)
        # The channel matrix, the namespace checks, the child's lifecycle
        # and the parent's calls after the launcher resumed it.
        self.assertGreaterEqual(total, 150)
        # The parent ran on after its child: the launcher reports the
        # parent's own exit once, after the child's lines.
        self.assertEqual(sio.count(EXIT_LINE.decode("ascii")), 1)
        self.assertGreater(sio.index(EXIT_LINE.decode("ascii")),
                           sio.index("nschild: OK\r\n"))
        # A child's handle carries the child's own pid to the provider.
        caller = re.search(r"nschild: /dev/video caller (\d+)\r\n", sio)
        self.assertIsNotNone(caller, sio)
        self.assertNotEqual(int(caller.group(1)), 0)

    def test_boot_manifest_matches_the_read(self):
        """The client read /system/drivers.man; compare what it saw with
        the packed image: the name, the size and the first record."""
        romfs = os.path.join(ROOT, IMAGE_SUBDIR, "sys", "recovery.romfs")
        if not os.path.exists(romfs):
            self.fail("%s missing; build the image first" % romfs)
        with open(romfs, "rb") as handle:
            _header, entries = romfspack.parse_image(handle.read())
        manifest = next(e for e in entries if e["name"] == "drivers.man")
        self.assertEqual(len(manifest["payload"]), MAN_SIZE)
        first = manifest["payload"][:MAN_RECORD].split(b"\x00")[0]
        self.assertEqual(first, b"sio.mod")

        sio = self.boot().sio_tx.decode("ascii", "replace")
        self.assertIn("ns: file read %d, first sio.mod\r\n" % MAN_RECORD, sio)
        self.assertIn("ns: file size %d\r\n" % MAN_SIZE, sio)

    def test_the_image_carries_the_channel_family(self):
        self.assertIn("_vfs_ns_bind", self.syms)
        self.assertIn("_vfs_ns_open", self.syms)
        self.assertIn("_vfs_channel_bind", self.syms)
        self.assertIn("_kos_ipc_call", self.syms)
        self.assertIn("_romfs_endpoint_entry", self.syms)
        self.assertIn("kos_call_entry", self.syms)
        self.assertNotIn("_ipc_syscall_call_object", self.syms)
        # Cold half, the placement production will use.
        self.assertGreaterEqual(self.syms["_vfs_ns_bind"] & 0xFFFF, 0x6000)
        self.assertLess(self.syms["_vfs_ns_bind"] & 0xFFFF, 0xA000)


if __name__ == "__main__":
    unittest.main()
