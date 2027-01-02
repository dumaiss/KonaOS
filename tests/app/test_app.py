"""Exercise APPs built by an independent SDK on the production board model."""

import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile
import unittest

from tests.test_programs import SDK_NAME, SDK_TARBALL
from tests.test_production_shell import CARD_PROMPT, ProductionShellReplay, STEP_LIMIT
from tests.z80sim import SoundPeer, StopSet, read_symbols

ROOT = Path(__file__).resolve().parents[2]
SIZE = 512


def le(data, offset):
    return struct.unpack_from("<I", data, offset)[0]


def catalog(data):
    """Return each ordered resource name and its catalog entry position."""
    start = SIZE * le(data, 28)
    count = int.from_bytes(data[18:20], "little")
    return {bytes(data[at:at + data[at + 60]]): at
            for at in range(start, start + count * 64, 64)}


def set_u32(data, offset, value):
    result = bytearray(data)
    struct.pack_into("<I", result, offset, value)
    return bytes(result)


class AppKit(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        workspace = tempfile.TemporaryDirectory(prefix="kos-app-", dir=os.environ.get("KOS_APP_TEST_ROOT"))
        cls.addClassCleanup(workspace.cleanup)
        cls.root = Path(workspace.name)
        with tarfile.open(SDK_TARBALL) as tar:
            tar.extractall(cls.root, filter="data")
        cls.kit = cls.root / SDK_NAME
        cls.example = cls.kit / "examples"
        subprocess.run(["make", "-s", "-j1", "app"], cwd=cls.example, check=True)
        guest = cls.root / "guest"
        guest.mkdir()
        for name in ("Makefile", "guest.c"):
            shutil.copyfile(Path(__file__).with_name(name), guest / name)
        subprocess.run(["make", "-s", "-j1", f"KOS_SDK_ROOT={cls.kit}"],
                       cwd=guest, check=True)
        cls.exe = guest / "build/user/guest.exe"
        cls.native = cls.exe.read_bytes()
        cls.game = (cls.example / "build/SIGNAL.APP").read_bytes()
        cls.resources = cls.root / "resources"
        cls.resources.mkdir()
        (cls.resources / "A").write_bytes(b"first")
        (cls.resources / "Z").write_bytes(b"last")
        cls.package = cls.root / "guest.app"
        cls.pack(cls.package)
        cls.data = cls.package.read_bytes()

    @classmethod
    def pack(cls, output, *args, native=None, check=True):
        return subprocess.run([sys.executable, str(cls.kit / "tools/apppack.py"),
                               str(native or cls.exe), str(output),
                               "--name", "é" * 32, "--version", "1.0",
                               "--resources", str(cls.resources),
                               "--icons", str(cls.example / "app/icon.txt"), *args],
                              check=check, text=True, capture_output=True)

    def test_preview_fields_and_independent_icon_fallback(self):
        binary = self.root / "preview"
        sdk = ROOT / "user/sdk"
        subprocess.run(["cc", "-std=c99", "-Wall", "-Wextra", "-Werror",
                        "-I", str(sdk / "kres/host"), "-I", str(sdk / "include"),
                        "-I", str(ROOT / "abi"),
                        str(Path(__file__).with_name("preview.c")),
                        str(sdk / "app/preview.c"), str(sdk / "app/icon.c"),
                        "-o", str(binary)], check=True)
        subprocess.run([binary], check=True)

    def test_layout_repeat_build_and_ordinary_kres_tools(self):
        new = self.root / "again.app"
        self.pack(new)
        self.assertEqual(self.data, new.read_bytes())
        self.assertEqual(self.data[512:520], b"KAPP\x01\0\0\0")
        self.assertEqual(self.data[520:552], "é".encode("cp850") * 32)
        self.assertEqual(self.data[512 + 226:512 + 231], bytes.fromhex("0001111000"))
        keys = catalog(self.data)
        self.assertEqual(list(keys), [b"A", b"APPINFO", b"EXEC.Z80", b"Z"])
        self.assertEqual(struct.unpack_from("<III", self.data, keys[b"APPINFO"] + 48),
                         (1, 1, 512))
        tool = self.kit / "tools/kres"
        extracted = self.root / "extract.exe"
        for args in (("verify", self.package), ("show", self.package, "APPINFO"),
                     ("extract", self.package, "EXEC.Z80", extracted)):
            subprocess.run([tool, *args], check=True, capture_output=True)
        self.assertEqual(extracted.read_bytes(), self.native)

    def test_second_program_for_the_desktop(self):
        both = self.root / "both.app"
        self.pack(both, "--kview", str(self.example / "build/user/signal.exe"))
        data = both.read_bytes()
        keys = catalog(data)
        self.assertEqual(list(keys), [b"A", b"APPINFO", b"EXEC.Z80", b"KVIEW.Z80", b"Z"])
        for name, want in ((b"EXEC.Z80", self.native), (b"KVIEW.Z80", (self.example / "build/user/signal.exe").read_bytes())):
            start = SIZE * le(data, keys[name] + 48)
            self.assertEqual(data[start:start + le(data, keys[name] + 56)], want)

    def test_invalid_inputs_preserve_existing_output(self):
        wrong = self.root / "wrong.exe"
        wrong.write_bytes(self.native[:-1])
        icons = self.root / "bad.txt"
        icons.write_text("4\n")
        for args, native in ((("--version", "x" * 17), None),
                             (("--icons", str(icons)), None),
                             (("--description", "\n"), None),
                             ((), wrong),
                             ((), self.root / "missing.exe")):
            with self.subTest(args=args, native=native):
                failed = self.pack(self.package, *args, native=native, check=False)
                self.assertNotEqual(failed.returncode, 0)
                self.assertEqual(self.package.read_bytes(), self.data)
        for name in ("APPINFO", "EXEC.Z80"):
            duplicate = self.resources / name
            duplicate.write_bytes(b"duplicate")
            try:
                failed = self.pack(self.package, check=False)
                self.assertIn("duplicate resource", failed.stderr)
                self.assertEqual(self.package.read_bytes(), self.data)
            finally:
                duplicate.unlink()

    def boot(self, files):
        """Use production shell override and disposable card contents."""
        replay = ProductionShellReplay.open("build", "konaos.bin", "konaos.map")
        machine = replay.make_cpu(True, files)
        replay.run_to(machine, CARD_PROMPT)
        replay.idle(machine)
        return replay, machine

    def test_shell_precedence_arguments_cwd_and_nested_status(self):
        r, z = self.boot({"SAME": self.native, "SAME.EXE": self.native,
                          "SAME.APP": b"bad", "GOOD.APP": self.data,
                          "BIN/FIRST.EXE": self.native, "FIRST.APP": self.data,
                          "EXEFIRST.EXE": self.native, "EXEFIRST.APP": b"bad"})
        for line, source in (('same "one two"', "SAME"), ('good "one two"', "GOOD.APP"),
                             ('/fs/GOOD.APP "one two"', "GOOD.APP")):
            with self.subTest(line=line):
                trace = r.type_line(z, line, CARD_PROMPT)
                self.assertIn('guest arg: one two', trace)
                self.assertIn('guest: /fs argc 1', trace)
                self.assertIn("GUEST SOURCE: /FS/" + source, trace.upper())
                self.assertIn('[exit 65535]', trace)
        self.assertIn("invalid APP", r.type_line(z, "same.app", CARD_PROMPT))
        self.assertIn("GUEST SOURCE: /FS/EXEFIRST.EXE", r.type_line(z, "exefirst", CARD_PROMPT).upper())
        self.assertIn("GUEST SOURCE: /FS/FIRST.APP", r.type_line(z, "first", CARD_PROMPT).upper())
        r.type_line(z, "shell", CARD_PROMPT)
        self.assertIn("[exit 65535]", r.type_line(z, "good.app", CARD_PROMPT))
        r.type_line(z, "exit", CARD_PROMPT)
        self.assertIn("[exit 65535]", r.type_line(z, "good.app", CARD_PROMPT))
        self.assertFalse(any(z.hid.fs2_slots))

    def test_app_launch_stack_and_file_custody(self):
        r, z = self.boot({"STACK.APP": self.data})
        report = json.loads((ROOT / "build/sys/user/shell/shell.report.json").read_text())
        stack = report["stack"]
        low, top = stack["base"], stack["top"]
        self.assertLessEqual(low, z.sp)
        self.assertLessEqual(z.sp, top)
        boundary = z.sp
        canary = bytes((i * 45 + 37) & 255 for i in range(boundary - low))
        for i, byte in enumerate(canary):
            z.wr(low + i, byte)
        free = r.free_pages(z)
        since = len(z.glyphs)
        z.hid.hid_queue.extend(b"stack.app \"one two\"\r")
        symbols = read_symbols(ROOT / "build/sys/user/shell/shell.map")
        verify = symbols["_kres_open_verified"]
        verify_page = z.mapper.physical(verify)
        # Bound guest instructions. Other mappings can visit the same PC
        # repeatedly while the shell is resolving the APP path.
        def verifying(_step):
            if z.mapper.dat_bank == 1 and z.mapper.physical(verify) == verify_page:
                return True

        self.assertIsNotNone(r.drive(z, STEP_LIMIT, {verify}, verifying),
                             "did not reach APP verification in the shell map")
        self.assertEqual((z.pc, z.mapper.dat_bank, z.mapper.physical(z.pc)),
                         (verify, 1, verify_page))
        z.nmi_pending = True
        r.run_to(z, CARD_PROMPT, since=since)
        r.idle(z)
        self.assertIn("[exit 65535]", r.trace(z, since))
        changed = [i for i, byte in enumerate(canary) if z.rd(low + i) != byte]
        self.assertTrue(changed)
        self.assertGreaterEqual(min(changed), 32)
        self.assertEqual(r.free_pages(z), free)
        self.assertFalse(any(z.hid.fs2_slots))
        print(f"mapped shell APP stack {top - low - min(changed)}/{top - low}; "
              f"untouched floor {min(changed)} bytes; restored pages {free}")

    def test_selected_package_prevents_fallback_on_lost_reopen(self):
        r, z = self.boot({"GONE.APP": self.data, "BIN/GONE.EXE": self.native})
        symbols = read_symbols(ROOT / "build/sys/user/shell/shell.map")
        crossing = symbols["_console_run_extent"]
        owner = z.mapper.physical(crossing)
        z.hid.hid_queue.extend(b"gone\r")
        # Other CODE and DATA banks can execute this virtual address
        # repeatedly. Bound the instruction count, not unrelated hits.
        def resolved(_):
            if z.mapper.physical(crossing) == owner:
                return True

        self.assertIsNotNone(r.drive(z, STEP_LIMIT, {crossing}, resolved),
                             "did not reach shell's resolved APP boundary")
        self.assertFalse(any(z.hid.fs2_slots))
        del z.hid.fs2_files[("GONE.APP",)]
        since = len(z.glyphs)
        r.run_to(z, CARD_PROMPT, since=since)
        trace = r.trace(z, since)
        self.assertIn("gone: not found", trace)
        self.assertNotIn("guest:", trace)
        self.assertFalse(any(z.hid.fs2_slots))

    def test_verified_open_keeps_literal_fat_name(self):
        other = bytearray(self.data)
        at = SIZE * le(other, catalog(other)[b"Z"] + 48)
        other[at:at + 4] = b"nope"
        exec_length = catalog(other)[b"EXEC.Z80"] + 56
        self.assertNotEqual(le(other, exec_length) % SIZE, 0)
        struct.pack_into("<I", other, exec_length, le(other, exec_length) + 1)
        r, z = self.boot({"PROBE.EXE": self.native, "ABCDEFGH.AP#": self.data,
                          "ABCDEFG#.AP#": other})
        trace = r.type_line(z, "probe resolve /fs/ABCDEFGH.AP#", CARD_PROMPT)
        self.assertIn("ordinary KRES nope", trace)
        self.assertIn("APP origin last", trace)
        self.assertIn("[exit 65535]", trace)
        self.assertFalse(any(z.hid.fs2_slots))

    def test_malformed_catalogs_refuse_without_later_search(self):
        keys = catalog(self.data)
        entry = keys[b"EXEC.Z80"]
        renamed = bytearray(self.data)
        renamed[entry:entry + 8] = b"FAR.Z80\0"
        renamed[entry + 60] = 7
        duplicate = bytearray(self.data)
        second = keys[b"Z"]
        duplicate[second:second + 8] = b"EXEC.Z80"
        duplicate[second + 60] = 8
        cases = {
            "PAST": self.data + b"x",
            "SHORT": self.data[:-1],
            "OVERFLOW": set_u32(self.data, entry + 48, 0xFFFFFFFE),
            "OVERLAP": set_u32(self.data, entry + 48, 1),
            "EMPTY": set_u32(self.data, entry + 56, 0),
            "NOEXEC": bytes(renamed),
            "DOUBLE": bytes(duplicate),
            "BADINFO": set_u32(self.data, keys[b"APPINFO"] + 56, 511),
            "MISPLACE": set_u32(self.data, keys[b"APPINFO"] + 48, 2),
            "RESERVED": self.data[:46] + b"x" + self.data[47:],
            "BADVER": self.data[:516] + b"\x02" + self.data[517:],
        }
        files = {f"{name}.APP": data for name, data in cases.items()}
        files.update({f"BIN/{name}.EXE": self.native for name in cases})
        r, z = self.boot(files)
        count = r.free_pages(z)
        for name in cases:
            with self.subTest(name=name):
                self.assertIn(f"{name}: invalid APP", r.type_line(z, name, CARD_PROMPT))
                self.assertFalse(any(z.hid.fs2_slots))
        self.assertEqual(r.free_pages(z), count)

    def test_packaged_native_refusal_stops_the_search(self):
        other = bytearray(self.data)
        entry = catalog(other)[b"EXEC.Z80"]
        other[SIZE * le(other, entry + 48)] = 0
        r, z = self.boot({"NATIVE.APP": other, "BIN/NATIVE.EXE": self.native})
        trace = r.type_line(z, "native", CARD_PROMPT)
        self.assertIn("native: invalid argument", trace)
        self.assertNotIn("guest:", trace)
        self.assertFalse(any(z.hid.fs2_slots))

    def test_renamed_game_reopens_plays_saves_and_loads_score(self):
        from collections import deque

        r, z = self.boot({"GAMES/ORIGIN.APP": self.game})
        z.sound_peer = SoundPeer()
        root_map = tuple(z.mapper.entries[8:])
        game_symbols = read_symbols(self.example / "build/user/signal/signal.map")
        input_at = game_symbols["_keyboard_getc"]
        stops = StopSet([input_at])

        def ready():
            for _ in range(32):
                result, _ = z.run(STEP_LIMIT, stops=stops, check_first=False)
                self.assertEqual(result, "stop", r.trace(z)[-240:])
                if z.mapper.dat_bank == 1 and tuple(z.mapper.entries[8:]) != root_map:
                    return
            self.fail("Signal Run did not reach input in the child map")

        def pixel(x, y):
            return z.vdp.vram[256 * y + x]

        layout = (self.example / "app/resources/ARENA.TXT").read_text().splitlines()
        locations = {c: (x, y) for y, row in enumerate(layout) for x, c in enumerate(row)}
        start, finish = locations["P"], locations["E"]
        beacons = frozenset((x, y) for y, row in enumerate(layout)
                            for x, tile in enumerate(row) if tile == "*")
        pending = deque([(start, beacons, b"")])
        seen = set()
        while pending:
            (x, y), left, keys = pending.popleft()
            if ((x, y), left) in seen:
                continue
            seen.add(((x, y), left))
            if (x, y) == finish:
                break
            for dx, dy, key in ((1, 0, b"d"), (-1, 0, b"a"),
                                (0, 1, b"s"), (0, -1, b"w")):
                at = (x + dx, y + dy)
                col, row = at
                if (0 <= row < len(layout) and 0 <= col < len(layout[row]) and
                    layout[row][col] != "#" and (at != finish or not left)):
                    pending.append((at, left - {at}, keys + key))
        else:
            self.fail("packaged level is unsolvable")
        self.assertGreater(len(keys), 10)

        r.type_line(z, "mv /GAMES/ORIGIN.APP /GAMES/MOVED.APP", CARD_PROMPT)
        z.hid.hid_queue.extend(b"/GAMES/MOVED.APP\r")
        ready()
        self.assertEqual(pixel(56 + 12 * start[0] + 4, 50 + 12 * start[1] + 4), 0xFF)
        self.assertFalse(any(z.hid.fs2_slots))
        self.assertGreaterEqual(r.free_pages(z), 78)
        sound_count = len(z.sound_peer.writes)
        timeline = z.tstates + 15_000_000
        while z.tstates < timeline:
            ready()
        melody = {(value & 0x0F) for port, value, _ in z.sound_peer.writes[sound_count:]
                  if port == 0xE0 and value & 0xF0 == 0x80}
        self.assertGreaterEqual(len(melody), 2)
        for key in keys:
            z.hid.hid_queue.append(key)
            ready()
        self.assertEqual(pixel(56 + 12 * finish[0] + 4, 50 + 12 * finish[1] + 4), 0xFF)
        z.hid.hid_queue.extend(b"p")
        ready()
        saved = z.hid.fs2_files[("SIGNAL.SAV",)]
        self.assertEqual(int.from_bytes(saved, "little"), len(keys))
        since = len(z.glyphs)
        z.hid.hid_queue.extend(b"q")
        r.run_to(z, CARD_PROMPT, since=since)
        r.idle(z)
        self.assertEqual(tuple(z.mapper.entries[8:]), root_map)
        self.assertEqual(z.hid.fs2_files[("GAMES", "MOVED.APP")], self.game)

        z.hid.hid_queue.extend(b"/GAMES/MOVED.APP\r")
        rendered = game_symbols["_gfx_text"]
        movie = StopSet([rendered])
        text = None
        for _ in range(32):
            result, _ = z.run(STEP_LIMIT, stops=movie, check_first=False)
            self.assertEqual(result, "stop")
            if (z.mapper.dat_bank == 1 and tuple(z.mapper.entries[8:]) != root_map and
                z.hl == 56 and z.de == 157):
                address = z.rd(z.sp + 2) + 256 * z.rd(z.sp + 3)
                text = bytes(z.rd(address + i) for i in range(34)).split(b"\0", 1)[0]
                break
        self.assertEqual(text, f"Moves 0   Saved {len(keys)}".encode())
        ready()
        z.hid.fs2_media = False
        since = len(z.glyphs)
        z.hid.hid_queue.extend(b"r")
        r.run_to(z, CARD_PROMPT, since=since)
        self.assertIn("resource error", r.trace(z, since))
        self.assertFalse(any(z.hid.fs2_slots))
