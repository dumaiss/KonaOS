"""Mapped production boot, installed bindings and a real shell/monitor
round trip. The launcher reports startup on its own serial lane. The root
pairs keyboard input with VIDEO output through the linked SDK."""

import hashlib
import json
import os
import re
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)

from replay import (SHELL_PROMPT, STEP_LIMIT, ConsoleReplay)  # noqa: E402
from z80sim import IocCommandPeer  # noqa: E402
import modpack  # noqa: E402
import romfspack  # noqa: E402

# The packed monitor artifact (pinned by user/monitor/ and the tooling
# tests; the store must deliver these exact bytes).  The identity moves
# with every relink of the monitor or of the libkos members it links.
MONITOR_SIZE = 20544
MONITOR_SHA256 = (
    "2b633511effc684fcc616fe0328a975c64ec53ba4aaaa244341553ccb9305aa6")

# The monitor's visible rows, decoded from the V9958 trace.
PROMPT = "Z80> "
BANNER = "KonaOS monitor"
SYSINFO = "system: abi 02 common E000"
# The monitor runs as the shell's child here, so its rows name the child's
# slot and bank (and no kernel-parent flag).
PROCESS = "process: pid 1 page0 %d flags 0000"
# The executive's dispatch counters: nothing has been unexpected or
# unclaimed, and the last source dispatched is the timer driver's tick
# (IRQ_CTC2, 2), the one interrupt the production image runs while the
# monitor waits for its input.
IRQ_LINE = "irq: unexpected 0000 unclaimed 0000 last 02"
PRODUCTION_DIR = "build"
PRODUCTION_IMAGE = "konaos.bin"

# The driver images the production store carries, in manifest order, with
# the endpoint classes each registers.
DRIVER_SET = (("sio.mod", (1,)), ("ioc.mod", (5,)), ("hid.mod", (4, 11)),
               ("v9958.mod", (2,)),
               ("timer.mod", (10,)), ("sound.mod", (9,)),
               ("joy.mod", (12,)), ("iocfat.mod", (7,)))

DRIVER_DEPS = {"hid.mod": ((5, 0),), "iocfat.mod": ((5, 0),)}

# IOC peer traffic: the lane's one bounded bring-up, then the IOC-FAT
# driver's FS2 exchange through its resolved IOC endpoint.
LINK_SYNC_REQUEST = 0x0C
PING_REQUEST = 0x01
PING_RESPONSE = 0x81


class ConsoleReplayBase(ConsoleReplay, unittest.TestCase):
    """Boot one image with the emulated peers the drivers talk to."""

    IMAGE_SUBDIR = PRODUCTION_DIR
    IMAGE_NAME = PRODUCTION_IMAGE

    def setUp(self):
        self.load_image()

    def make_peer(self):
        return IocCommandPeer()

    def start(self):
        """Boot with the emulated peers."""
        z = self.make_cpu()
        z.hid = z.ioc_peer = self.make_peer()
        # A smoke image (KOS_SMOKE_HOST_SYNC) holds its first byte until
        # the host's sync sequence arrives: preload it.
        self.start_kernel(z, host_sync=getattr(self, "HOST_SYNC", b""))
        return z

    def read_sio(self, z):
        return bytes(z.sio_tx)

    def read_trace(self, z):
        return self.trace(z)

    def type_line(self, z, text, expect, limit=STEP_LIMIT):
        self.send_raw(z, text, expect, limit=limit)


class TestProductionImage(ConsoleReplayBase):
    """`build/konaos.bin`: the store's drivers and the shell."""

    def test_boot_lanes_and_driver_store(self):
        z = self.start()
        self.boot_to_shell(z)
        sio = self.read_sio(z)
        trace = self.read_trace(z)

        for line in (b"KonaOS 0.0\r\n", b"platform: Zephyr-80\r\n",
                     b"kernel entry: OK\r\n", b"serial: OK\r\n", b"drivers: ready\r\n"):
            self.assertIn(line, sio)
        self.assertEqual(sio.count(b"\n"), 5, sio)
        self.assertNotIn(b": unavailable 0x", sio)
        self.assertNotIn(b"FAIL", sio)

        self.assertNotIn("drivers: ready", trace)
        self.assertIn(SHELL_PROMPT, trace)
        self.assertNotIn(BANNER, trace)
        self.assertNotIn(PROMPT, trace)

        # The production image links no acceptance symbol at all.
        for name in ("_kos_target_test_late", "_kos_target_test_syscall"):
            self.assertNotIn(name, self.syms)

        self.assert_driver_store()

    def test_the_shell_runs_the_monitor_session(self):
        z = self.start()
        self.boot_to_shell(z)
        # The shell is the boot program: it prompts on the visible lane
        # and the launcher writes no line until the run ends.
        self.assertIn(SHELL_PROMPT, self.read_trace(z))

        # `monitor` is found in the shell's path and runs as its child;
        # `X` is the monitor's own exec path: a missing argument reports
        # its ARG error and an absent program the code.
        self.type_line(z, b"monitor\r", PROMPT)
        child_page = self.nucleus_bytes(z, self.syms["_kos_dat_images"] + 8, 1)[0]
        self.type_line(z, b"r\r", SYSINFO)
        self.type_line(z, b"X\r", "ERR: ARG")
        self.type_line(z, b"X /system/nosuch.exe\r", "ERR: 05")
        self.type_line(z, b"q\r", SHELL_PROMPT)
        trace = self.read_trace(z)
        for line in (SYSINFO, PROCESS % child_page, IRQ_LINE):
            self.assertIn(line, trace)
        self.assertEqual(trace.count(BANNER), 1)
        # The monitor was the shell's child: its exit is the shell's
        # business, not a launcher event.
        self.assertNotIn("boot: ", trace)
        self.assertNotIn("monitor: exit status", trace)

    def test_ioc_lane_serves_the_filesystem_driver(self):
        z = self.start()
        self.boot_to_shell(z)
        peer = z.ioc_peer
        requests = [entry[0] for entry in peer.requests]
        # The IOC driver's one bounded LINK_SYNC bring-up, then the
        # IOC-FAT driver's FS2 commands (the driver calls its
        # dependency directly; there is no class shim).
        self.assertEqual(requests[0], LINK_SYNC_REQUEST)
        self.assertIn(0x30, requests)  # CMD_FS2_CAPS
        self.assertEqual(peer.channel_resets, 1)
        self.assertEqual(peer.hunt_writes, 1)
        self.assertEqual(peer.rts_asserts, peer.rts_releases)
        self.assertTrue(peer.requests, "no command reached the peer")

    def test_store_payload_identity(self):
        store = os.path.join(ROOT, PRODUCTION_DIR, "sys", "recovery.romfs")
        entries = self.load_store(store)
        # The packed payloads are exactly the store manifest
        # tools/systemgen.py generated from systems/production.json.
        manifest = os.path.join(ROOT, PRODUCTION_DIR, "sys", "store.json")
        self.assertEqual(sorted(entries), sorted(self.manifest_names(
            manifest)))
        monitor = entries["monitor.exe"]["payload"]
        self.assertEqual(len(monitor), MONITOR_SIZE)
        self.assertEqual(hashlib.sha256(monitor).hexdigest(),
                         MONITOR_SHA256)

    def assert_driver_store(self):
        files = self.romfs_entries()
        manifest = self.manifest_names(os.path.join(ROOT, "build", "sys", "modules", "drivers.man"))
        self.assertEqual(manifest, [name for name, _classes in DRIVER_SET])
        generation = self.checked_link["driver_generation"]
        for name, classes in DRIVER_SET:
            record = files[name]["payload"]
            info = modpack.parse_bound(record, name)
            selected = self.checked_link["drivers"][name.removesuffix(".mod")]
            self.assertEqual(record, modpack.bound_container(selected, generation), name)
            self.assertEqual([(klass, instance, version)
                              for klass, instance, version, _flags, _number, _dispatch
                              in info["endpoints"]],
                             [(klass, 0, 1) for klass in classes], name)
            self.assertEqual({number for _name, _type, number, _object in info["publications"]},
                             {endpoint[4] for endpoint in info["endpoints"]}, name)
            if name in DRIVER_DEPS:
                self.assertEqual([(klass, instance) for klass, instance, _ in info["dependencies"]],
                                 list(DRIVER_DEPS[name]), name)
                for _, _, number in info["dependencies"]:
                    self.assertGreater(number, 0, name)

    def test_routes_use_separate_live_endpoints(self):
        files = self.romfs_entries()
        published = {}
        for name, _ in DRIVER_SET:
            info = modpack.parse_bound(files[name]["payload"], name)
            for path, kind, _, _ in info["publications"]:
                self.assertNotEqual(kind, 6)
                published[path] = kind
        self.assertNotIn("/console", published)
        for path, kind in (("/input/keyboard", 4), ("/video", 2), ("/serial/0", 1)):
            self.assertEqual(published[path], kind)

    @staticmethod
    def manifest_names(path):
        """Entry names of a packed store or of a driver boot manifest."""
        if path.endswith("drivers.man"):
            with open(path, "rb") as handle:
                data = handle.read()
            return [data[i:i + 24].split(b"\0")[0].decode()
                    for i in range(0, len(data), 24)]
        with open(path) as handle:
            return [entry["name"] for entry in json.load(handle)["files"]]

    @staticmethod
    def load_store(path):
        with open(path, "rb") as handle:
            _header, entries = romfspack.parse_image(handle.read())
        return {entry["name"]: entry for entry in entries}


if __name__ == "__main__":
    unittest.main()
