"""The boot loader (boot/loader.asm) on the simulator, over its serial port:
an empty machine is brought up from the PC, also after a power cut."""

import unittest
from pathlib import Path

from tests.replay import ProductionConsoleReplay, ROOT
from tests.z80sim import Ctc, IocCommandPeer, SerialLink, V9958Peer, Z80
from tools import flashimage, pack_image

BUILD = Path(ROOT) / "build"
PAGE = 0x2000
FLASH = 0x80000
SOH, STX, EOT, ACK, NAK, CAN = 1, 2, 4, 6, 0x15, 0x18


def make_image(body, label="test"):
    """An image for tests that never run it."""
    pages = -(-(len(body) + 0x100) // PAGE)
    image = bytearray(b"\xFF" * 0x100 + body).ljust(pages * PAGE, b"\xFF")
    pack_image.write_header(image, pages, label)
    return bytes(image)


def pattern(size, seed=1):
    value, out = seed, bytearray()
    while len(out) < size:
        value = (value * 1103515245 + 12345) & 0x7FFFFFFF
        out += value.to_bytes(4, "little")
    return bytes(out[:size])


class XmodemSender:
    """The PC's side. `faults` maps the n-th sent block to what goes wrong:
    "damage" a byte, "short" a block, "deaf" for the answer to it."""

    def __init__(self, data, size=1024, faults=None, limit=None):
        self.data, self.size = data, size
        self.faults = dict(faults or {})
        self.at, self.number, self.sent = 0, 1, 0
        self.last = None
        self.state = "wait"
        self.limit = limit          # blocks until the PC goes silent

    def block(self):
        size = self.size if len(self.data) - self.at >= self.size else 128
        chunk = self.data[self.at:self.at + size].ljust(size, b"\x1A")
        self.length = size
        crc = pack_image.crc16(chunk, 0).to_bytes(2, "big")
        return bytes((STX if size == 1024 else SOH, self.number & 255,
                      ~self.number & 255)) + chunk + crc

    def send(self):
        if self.at >= len(self.data):
            self.state = "end"
            return bytes((EOT,))
        if self.sent == self.limit:
            self.state = "silent"
            return b""
        self.state = "sent"
        packet = bytearray(self.block())
        self.fault = self.faults.pop(self.sent, None)
        self.sent += 1
        if self.fault == "damage":
            packet[77] ^= 0x10
        if self.fault == "short":
            del packet[60:75]
        return bytes(packet)

    def answer(self, byte):
        if self.state in ("done", "silent"):
            return b""
        if byte == CAN:
            self.state = "cancelled"
        elif self.state == "wait" and byte == ord("C"):
            return self.send()
        elif self.state == "sent" and byte == ACK:
            if self.fault == "deaf":
                self.fault = None
                self.sent += 1
                return bytes(self.block())
            self.at += self.length
            self.number += 1
            return self.send()
        elif self.state == "sent" and byte in (NAK, ord("C")):
            return self.send()
        elif self.state == "end" and byte == ACK:
            self.state = "done"
        return b""


class LoaderCase(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.loader = (BUILD / "loader/loader.bin").read_bytes()
        cls.konaos = (BUILD / "konaos.img").read_bytes()

    def machine(self, flash):
        z = Z80(bytes(flash).ljust(FLASH, b"\xFF"), pattern(1 << 20, 7))
        z.serial_link = SerialLink()
        return z

    def text(self, z, since=0):
        return bytes(z.sio_tx[since:]).decode("latin-1")

    def run_to(self, z, expect, since=0, seconds=60):
        end = z.tstates + seconds * 10_000_000
        while expect not in self.text(z, since):
            self.assertLess(z.tstates, end, self.text(z, since)[-300:])
            z.run(2000)
        return self.text(z, since)

    def key(self, z, key, expect="> ", seconds=60):
        since = len(z.sio_tx)
        z.serial_link.send(key.encode(), z.tstates)
        return self.run_to(z, expect, since, seconds)

    def monitor(self, z):
        """Reset, with Escape held in the terminal."""
        for _ in range(8):
            z.run(3000)
            z.serial_link.send(b"\x1b", z.tstates)
        self.run_to(z, "start again\r\n> ")
        self.settle(z)
        z.serial_link.overruns = 0      # the Escapes nobody read

    def settle(self, z):
        while z.serial_link.pending or z.serial_link.flight:
            z.run(1000)
        z.run(3000)

    def load(self, z, sender, seconds=200):
        since = len(z.sio_tx)
        z.serial_link.send(b"l", z.tstates)
        self.run_to(z, "stops.\r\n", since)
        at = len(z.sio_tx) - len(self.text(z, since).split("stops.\r\n")[1])
        begin = at
        end = z.tstates + seconds * 10_000_000
        while sender.state not in ("done", "cancelled"):
            self.assertLess(z.tstates, end, (sender.state, sender.sent))
            z.run(500)
            for byte in bytes(z.sio_tx[at:]):
                z.serial_link.send(sender.answer(byte), z.tstates)
                at += 1
            if sender.state == "silent" and "\r\n> " in self.text(z, begin):
                return self.text(z, begin)
        return self.run_to(z, "\r\n> ", at, 100)


class LoaderTests(LoaderCase):
    def test_size_and_pages(self):
        self.assertEqual(PAGE, len(self.loader))
        full = flashimage.build(self.loader, self.konaos)
        self.assertEqual((BUILD / "konaos-flash.bin").read_bytes(), full)
        self.assertEqual(b"\xFF" * (2 * PAGE), full[-2 * PAGE:])
        broken = bytearray(self.konaos)
        broken[5000] ^= 1
        with self.assertRaisesRegex(pack_image.LayoutError, "checksum"):
            flashimage.build(self.loader, bytes(broken))

    def test_empty_flash_goes_to_the_monitor(self):
        z = self.machine(self.loader)
        text = self.run_to(z, "> ")
        self.assertIn("KonaOS loader 1.0.0", text)
        self.assertIn("no KonaOS", text)
        self.assertIn("chip   BFB7", self.key(z, "i"))
        self.assertIn("no KonaOS", self.key(z, "b"))
        self.assertIn("No image in RAM", self.key(z, "x"))
        self.assertIn("No image in RAM", self.key(z, "f"))
        self.assertIn("write the image", self.key(z, "?"))
        self.assertEqual(0, z.flash.erases + z.flash.programs)
        self.assertEqual(0, z.serial_link.tx_overwrites)

    def test_an_nmi_does_no_harm(self):
        z = self.machine(self.loader)
        self.run_to(z, "> ")
        for _ in range(20):
            z.nmi_pending = True
            z.run(777)
        self.assertIn("chip   BFB7", self.key(z, "i"))

    def test_escape_and_other_keys_at_the_start(self):
        image = make_image(pattern(3 * PAGE))
        z = self.machine(self.loader + image)
        self.monitor(z)
        self.assertIn("KonaOS 1.0.0 test, 4 pages", self.key(z, "I"))
        self.assertIn("good", self.key(z, "V"))
        # R starts over, and now nobody presses Escape.
        since = len(z.sio_tx)
        z.serial_link.send(b"r", z.tstates)
        self.run_to(z, "Escape for the monitor", since)
        # About 3 s, so that a PC can open its port again after the reset.
        start = z.tstates
        for _ in range(2500):
            z.serial_link.send(b"q", z.tstates)
            z.run(20000)
            if z.i == 1 and z.mapper.entries[0] == 1:
                break
        self.assertEqual((1, 1), (z.i, z.mapper.entries[0]))
        self.assertGreater(z.tstates - start, 25_000_000)

    def test_damaged_images(self):
        good = make_image(pattern(3 * PAGE))
        for at, where in ((0xE0, "magic"), (0xE7, "pages"), (0xF0, "label"), (0x10, "vector")):
            bad = bytearray(good)
            bad[at] ^= 1
            with self.subTest(where=where):
                self.assertIn("no KonaOS", self.run_to(self.machine(self.loader + bad), "> "))
        bad = bytearray(good)
        bad[2 * PAGE + 99] ^= 0x40
        z = self.machine(self.loader + bad)
        self.monitor(z)
        self.assertIn("checksum WRONG", self.key(z, "v"))

    def test_load_and_flash(self):
        old = make_image(pattern(5 * PAGE, 3), "old")
        # The second half is the same: those blocks are left alone.
        new = make_image(pattern(5 * PAGE, 4)[:0x5000] + pattern(5 * PAGE, 3)[0x5000:], "new")
        z = self.machine(self.loader + old)
        self.monitor(z)
        text = self.load(z, XmodemSender(new))
        self.assertIn("KonaOS 1.0.0 new, 6 pages", text)
        self.assertIn("checksum good", text)
        self.assertEqual(0, z.serial_link.overruns)
        self.assertEqual(new, bytes(z.phys[0xC3 * PAGE:0xC3 * PAGE + len(new)]))
        self.assertEqual(0, z.flash.erases)
        # Anything but Y leaves the flash alone.
        self.key(z, "f", "Y/N ")
        self.key(z, "n")
        self.assertEqual(0, z.flash.erases)
        self.key(z, "f", "Y/N ")
        text = self.key(z, "y")
        self.assertIn("checksum good", text)
        self.assertEqual(self.loader + new, bytes(z.phys[:PAGE + len(new)]))
        self.assertEqual(b"\xFF" * (FLASH - PAGE - len(new)), bytes(z.phys[PAGE + len(new):FLASH]))
        self.assertIn("%d blocks written" % z.flash.erases, text)
        self.assertEqual(6, z.flash.erases)
        self.assertEqual(0, z.flash.faults)

    def test_a_bad_line(self):
        image = make_image(pattern(4 * PAGE))
        for size in (1024, 128):
            faults = {0: "damage", 3: "damage", 5: "short", 8: "deaf", 11: "short", 12: "damage"}
            z = self.machine(self.loader)
            self.run_to(z, "> ")
            sender = XmodemSender(image, size, faults)
            with self.subTest(size=size):
                self.assertIn("checksum good", self.load(z, sender))
                self.assertFalse(sender.faults)
                self.assertEqual(image, bytes(z.phys[0xC3 * PAGE:0xC3 * PAGE + len(image)]))

    def test_refused_files(self):
        z = self.machine(self.loader)
        self.run_to(z, "> ")
        image = make_image(pattern(4 * PAGE))
        damaged = bytearray(image)
        damaged[0x4321] ^= 2
        for data, answer in ((pattern(9000), "no KonaOS"), (image[:-PAGE], "not complete"),
                             (bytes(damaged), "checksum WRONG"), (bytes(61 * PAGE), "too large")):
            with self.subTest(answer=answer):
                self.assertIn(answer, self.load(z, XmodemSender(data)))
                self.assertIn("No image in RAM", self.key(z, "f"))
        # The common page behind the last image page was never touched.
        self.assertEqual(0, z.flash.erases)

    def test_the_sender_goes_silent(self):
        z = self.machine(self.loader)
        self.run_to(z, "> ")
        image = make_image(pattern(4 * PAGE))
        self.assertIn("connection was lost", self.load(z, XmodemSender(image, limit=5)))
        self.assertIn("No image in RAM", self.key(z, "x"))
        self.assertIn("checksum good", self.load(z, XmodemSender(image)))
        # Escape while it waits for the first block.
        self.key(z, "l", "C")
        self.assertIn("connection was lost", self.key(z, "\x1b").replace("Stopped", "connection was lost"))


class PowerCutTests(LoaderCase):
    """The power fails at many moments of F."""

    def test_every_phase(self):
        old = make_image(pattern(3 * PAGE, 5), "old")
        new = make_image(pattern(3 * PAGE, 6), "new")
        z = self.machine(self.loader + old)
        self.monitor(z)
        self.load(z, XmodemSender(new))
        self.key(z, "f", "Y/N ")
        since = len(z.sio_tx)
        z.serial_link.send(b"y", z.tstates)
        cuts = []
        end = z.tstates + 60 * 10_000_000
        while "blocks written" not in self.text(z, since):
            self.assertLess(z.tstates, end, self.text(z, since))
            z.run(37000)
            if z.flash.erases:
                # The rest of the chip is empty in this test.
                cuts.append(bytes(z.power_cut()[:PAGE + len(new)]))
        self.assertGreater(len(cuts), 40)
        outcomes = set()
        for flash in cuts:
            self.assertEqual(self.loader, bytes(flash[:PAGE]))
            after = self.machine(flash)
            whole = flash[PAGE:] == new
            text = self.run_to(after, "monitor" if whole else "> ")
            self.assertEqual(whole, "KonaOS 1.0.0 new" in text, repr(text))
            self.assertNotIn("old", text)
            outcomes.add(whole)
        self.assertIn(False, outcomes)
        # The worst of them is repaired the same way.
        after = self.machine(cuts[len(cuts) // 2])
        self.run_to(after, "> ")
        self.load(after, XmodemSender(new))
        self.key(after, "f", "Y/N ")
        self.assertIn("checksum good", self.key(after, "y"))
        self.assertEqual(self.loader + new, bytes(after.phys[:PAGE + len(new)]))


class BringUpTests(LoaderCase):
    """The real KonaOS, from an empty chip."""

    def board(self, flash):
        r = ProductionConsoleReplay.open("build", "konaos.bin")
        z = self.machine(flash)
        z.vdp = z.vdp_peer = V9958Peer()
        z.hid = z.ioc_peer = IocCommandPeer(fs2_media=True)
        Ctc().attach(z)
        r.reset_glyphs(z)
        r.request_shell(z)
        return r, z

    def shell(self, r, z, first):
        r.run_to(z, "/> ")
        self.assertEqual(first, z.phys[r.nucleus_address(r.syms["_kos_image_first"])])

    def test_link_survives_a_busy_ioc(self):
        """A request that gets no clocks leaves a byte in the transmitter.
        The link must not stay dead after that."""
        for start, end in ((10_000_000, 16_000_000), (43_000_000, 54_000_000),
                           (62_000_000, 68_000_000)):
            with self.subTest(start=start):
                r, z = self.board((BUILD / "konaos.bin").read_bytes())
                while z.tstates < start:
                    z.run(500)
                z.hid.blocked = True
                while z.tstates < end:
                    z.run(500)
                z.hid.blocked = False
                z.run(20_000_000)
                z.hid.hid_queue.extend(b"ab")
                z.run(10_000_000)
                self.assertEqual(0, len(z.hid.hid_queue))
                self.assertFalse(z.hid.tx_full)

    def test_short_usb_work_needs_no_recovery(self):
        """The controller services USB for milliseconds with READY asserted. A
        request waits for it: no reset of the lane, no LINK_SYNC."""
        r, z = self.board((BUILD / "konaos.bin").read_bytes())
        while z.tstates < 62_000_000:
            z.run(5000)
        resets, offers = z.hid.channel_resets, z.hid.rts_asserts
        syncs = sum(q[0] == 0x0C for q in z.hid.requests)
        commands = len(z.hid.requests)
        for i in range(40):
            z.hid.hid_queue.extend(b"a")
            z.hid.blocked = True
            end = z.tstates + 50_000 * (1 + i % 5)     # 5 to 25 ms
            while z.tstates < end:
                z.run(200)
            z.hid.blocked = False
            z.run(150_000)
        z.run(5_000_000)
        self.assertEqual(0, len(z.hid.hid_queue))
        commands = len(z.hid.requests) - commands
        self.assertGreater(commands, 39)
        self.assertGreater(z.hid.rts_asserts - offers, commands + 40)
        self.assertEqual(resets, z.hid.channel_resets)
        self.assertEqual(syncs, sum(q[0] == 0x0C for q in z.hid.requests))

    def test_input_survives_a_busy_ioc(self):
        """USB enumeration can block the controller while KonaOS tests the
        link. The keyboard must work afterwards."""
        r, z = self.board((BUILD / "konaos.bin").read_bytes())
        while z.tstates < 10_000_000:
            z.run(5000)
        z.hid.stall = True
        while z.tstates < 16_000_000:
            z.run(5000)
        z.hid.stall = False
        z.run(40_000_000)
        z.hid.hid_queue.extend(b"ab")
        z.run(20_000_000)
        self.assertEqual(0, len(z.hid.hid_queue))

    def test_empty_machine_to_desktop_image(self):
        r, z = self.board(self.loader)
        self.run_to(z, "> ")
        start = z.tstates
        text = self.load(z, XmodemSender(self.konaos))
        self.assertIn("checksum good", text)
        loaded = z.tstates
        self.assertEqual(0, z.serial_link.overruns)
        # X tries it from RAM first; the flash stays empty.
        z.serial_link.send(b"x", z.tstates)
        self.shell(r, z, 0xC3)
        self.assertEqual(b"\xFF" * (FLASH - PAGE), bytes(z.phys[PAGE:FLASH]))

        r, z = self.board(self.loader)
        self.run_to(z, "> ")
        self.load(z, XmodemSender(self.konaos))
        self.key(z, "f", "Y/N ")
        begin = z.tstates
        self.assertIn("checksum good", self.key(z, "y", seconds=100))
        print("loader: %.1f s to receive, %.1f s to flash and verify %d pages" % (
            (loaded - start) / 1e7, (z.tstates - begin) / 1e7, len(self.konaos) // PAGE))
        self.assertEqual(flashimage.build(self.loader, self.konaos), bytes(z.phys[:FLASH]))

        r, z = self.board(z.phys[:FLASH])
        self.shell(r, z, 1)
        print("loader: prompt after %.2f s" % (z.tstates / 1e7))


if __name__ == "__main__":
    unittest.main()
