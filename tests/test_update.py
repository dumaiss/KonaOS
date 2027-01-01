"""kflash and kboot (user/update): KonaOS gives the machine to another one,
which starts from RAM or is written to flash by the boot loader."""

import random
import unittest
from pathlib import Path

from tests.replay import ProductionConsoleReplay, ROOT
from tests.test_loader import FLASH, LoaderCase, PAGE, pattern
from tests.z80sim import Ctc, IocCommandPeer, SoundPeer, V9958Peer
from tools import flashimage, pack_image

BUILD = Path(ROOT) / "build"
RAM = 0xC3


def variant(image, label="new"):
    """The same KonaOS with another label, and other bytes where nothing
    looks: the fill behind the last store file."""
    image = bytearray(image)
    assert image[-64:] == b"\xFF" * 64
    image[-64:] = pattern(64)
    image[pack_image.HEADER:pack_image.HEADER_END] = b"\xFF" * 32
    pack_image.write_header(image, len(image) // PAGE, label)
    return bytes(image)


class UpdateTests(LoaderCase):
    def setUp(self):
        self.new = variant(self.konaos)
        self.full = flashimage.build(self.loader, self.konaos)

    def board(self, flash=None, files=None, level=77):
        self.r = ProductionConsoleReplay.open("build", "konaos.bin")
        z = self.machine(flash or self.full)
        z.vdp = z.vdp_peer = V9958Peer()
        card = {"NEW.IMG": self.new}
        for name in ("kflash", "kboot"):
            card[name.upper() + ".EXE"] = (BUILD / "sys/user" / (name + ".exe")).read_bytes()
        card.update(files or {})
        z.hid = z.ioc_peer = IocCommandPeer(fs2_media=True, fs2_files=card, level=level)
        z.sound_peer = SoundPeer()
        Ctc().attach(z)
        self.r.reset_glyphs(z)
        self.r.request_shell(z)
        return z

    def first(self, z):
        return z.phys[self.r.nucleus_address(self.r.syms["_kos_image_first"])]

    def line(self, z, text, expect="/> "):
        since = len(z.glyphs)
        z.hid.hid_queue.extend(text.encode() + b"\r")
        self.r.run_to(z, expect, since=since, limit=400_000_000)
        return self.r.trace(z, since)

    def agree(self, z):
        """Y, then hold Escape for the shell of the next KonaOS."""
        since = len(z.glyphs)
        z.hid.hid_queue.extend(b"y")
        self.r.run_to(z, "\n", since=since)
        return since

    def shell_again(self, z, since):
        self.r.request_shell(z)
        self.r.run_to(z, "/> ", since=since, limit=800_000_000)

    def test_kboot_and_reset(self):
        z = self.board()
        self.r.run_to(z, "/> ")
        self.assertEqual(1, self.first(z))
        begin = z.tstates
        text = self.line(z, "/fs/kboot.exe /fs/new.img", "Y/N ")
        self.assertIn("KonaOS 1.0.0 new, %d pages" % (len(self.new) // PAGE), text)
        print("kboot: %.1f s to load %d pages" % ((z.tstates - begin) / 1e7, len(self.new) // PAGE))
        self.shell_again(z, self.agree(z))
        self.assertEqual(RAM, self.first(z))
        self.assertEqual(self.full, bytes(z.phys[:FLASH]))
        # The tried KonaOS works, also its card and its store.
        self.assertIn("KBOOT", self.line(z, "ls /fs").upper())
        self.assertIn("usage: kboot", self.line(z, "/fs/kboot.exe"))
        # And it can start the next one.
        self.line(z, "/fs/kboot.exe /fs/new.img", "Y/N ")
        self.shell_again(z, self.agree(z))
        self.assertEqual(RAM, self.first(z))

    def test_kflash(self):
        z = self.board()
        self.r.run_to(z, "/> ")
        text = self.line(z, "/fs/kflash.exe /fs/new.img", "Y/N ")
        self.assertIn("replaces the installed KonaOS", text)
        self.assertEqual(0, z.flash.erases)
        since, begin = self.agree(z), z.tstates
        self.shell_again(z, since)
        print("kflash: %.1f s until the new prompt" % ((z.tstates - begin) / 1e7))
        self.assertEqual(1, self.first(z))
        self.assertEqual(self.loader + self.new, bytes(z.phys[:PAGE + len(self.new)]))
        self.assertEqual(0, z.flash.faults)
        # Only the header and the last block were different.
        self.assertEqual(2, z.flash.erases)
        self.assertIn("Update from KonaOS", self.text(z))

    def test_scattered_pages_are_brought_together(self):
        """The mover alone: pages of the image lie anywhere, also in each
        other's places, and nothing else is needed to stay."""
        program = (BUILD / "sys/user/kboot.exe").read_bytes()
        at = program.index(bytes.fromhex("f3010f003effed79"))
        code = program[at:program.index(b"KLOAD\1", at) + 6]
        rng = random.Random(5)
        everywhere = list(range(0x80, 0xFF))
        for case in range(12):
            count = rng.choice((1, 2, 45, 60))
            places = rng.sample(everywhere, count + 1)
            if case == 0:           # every page in the place of its neighbour
                count = 60
                places = [RAM + (n + 1) % 60 for n in range(60)] + [0x90]
            stub = places.pop()
            loop = b"\x18\xFE"
            image = loop + pattern(count * PAGE - 2, case + 1)
            loader = (loop.ljust(0x70, b"\xFF") + b"KLOAD\1") if case % 4 else b""
            target = RAM if case % 2 else 0
            z = self.machine(loader)
            for n, page in enumerate(places):
                z.phys[page * PAGE:(page + 1) * PAGE] = image[n * PAGE:(n + 1) * PAGE]
            z.phys[stub * PAGE:stub * PAGE + len(code)] = code
            head = bytes((target, count)) + bytes(places)
            z.phys[stub * PAGE + 0x400:stub * PAGE + 0x400 + len(head)] = head
            z.mapper.entries[8:16] = [stub] * 8
            z.mapper.dat_bank, z.mapper.map_enable = 1, 1
            z.pc = 0
            for _ in range(400):
                if z.i == RAM and z.pc < 2:
                    break
                z.run(20000)
            with self.subTest(case=case, count=count):
                self.assertEqual((RAM, 0), (z.i, z.pc))
                self.assertEqual(RAM if target or not loader else 0, z.mapper.entries[0])
                self.assertEqual((0, 0xFF), (z.mapper.dat_bank, z.mapper.entries[7]))
                self.assertEqual(image, bytes(z.phys[RAM * PAGE:(RAM + count) * PAGE]))

    def test_refusals(self):
        broken = bytearray(self.new)
        broken[0x12345] ^= 1
        z = self.board(files={"BAD.IMG": bytes(broken), "SHORT.IMG": self.new[:-PAGE],
                              "TEXT.IMG": b"hello" * 2000})
        self.r.run_to(z, "/> ")
        for name, reason in (("bad", "checksum is wrong"), ("short", "not complete"),
                             ("text", "not a KonaOS image"), ("none", "cannot open")):
            with self.subTest(name=name):
                self.assertIn(reason, self.line(z, "/fs/kflash.exe /fs/%s.img" % name))
        self.line(z, "/fs/kflash.exe /fs/new.img", "Y/N ")
        self.line(z, "n")
        self.assertEqual(0, z.flash.erases + z.flash.programs)

        z = self.board(level=75)
        self.r.run_to(z, "/> ")
        self.assertIn("needs IOC firmware 76, this machine has 75",
                      self.line(z, "/fs/kflash.exe /fs/new.img"))

        # KonaOS from flash page 0, as konaos.bin has it: nothing to hand over to.
        z = self.board(flash=(BUILD / "konaos.bin").read_bytes())
        self.r.run_to(z, "/> ")
        self.assertIn("no boot loader", self.line(z, "/fs/kflash.exe /fs/new.img"))

    def test_power_cut_is_repaired_by_the_monitor(self):
        z = self.board(flash=flashimage.build(self.loader, variant(self.konaos, "old")))
        self.r.run_to(z, "/> ")
        self.line(z, "/fs/kflash.exe /fs/new.img", "Y/N ")
        self.agree(z)
        while z.flash.erases < 1:
            z.run(20000)
        z.run(200000)
        after = self.machine(bytes(z.power_cut()[:FLASH]))
        self.assertIn("no KonaOS", self.run_to(after, "> "))
        self.assertEqual(self.loader, bytes(after.phys[:PAGE]))


if __name__ == "__main__":
    unittest.main()
