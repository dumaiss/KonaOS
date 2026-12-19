"""Host checks for the XL4 reader and native KDRV metadata."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from tools import modpack

ROOT = Path(__file__).resolve().parent.parent
GENERATION = "ab" * 32


def rel_text(module, areas, symbols, chunks):
    """Build an XL4 .rel text file (the sdasz80 subset the packer reads).

    areas:   list of (name, size)
    symbols: list of (name, value, area index); an entry with a `None`
             area is a reference to a symbol another object defines.
    chunks:  list of (area_index, addr, data, groups); each group is a
             (mode, rtp, ref) relocation, `rtp` being the offset of the
             patched word inside the chunk data and `ref` either an index
             or a symbol name.

    Returns (text, {symbol name: index in the object's symbol table}).
    """
    refs = [item for item in symbols if item[2] is None]
    defs = [item for item in symbols if item[2] is not None]
    index = dict((item[0], position) for position, item in
                 enumerate(refs + defs))
    lines = [
        "XL4",
        "H %d areas %X global symbols" % (len(areas), len(refs + defs)),
        "M %s" % module,
        "O -mz80 sdcccall(1)",
    ]
    for name, _value, _area in refs:
        lines.append("S %s Ref00000000" % name)
    for area_index, (name, size) in enumerate(areas):
        lines.append("A %s size %X flags 0 addr 0" % (name, size))
        for sym_name, value, area in defs:
            if area == area_index:
                lines.append("S %s Def%08X" % (sym_name, value))
    for area, addr, data, groups in chunks:
        vals = [addr & 0xFF, (addr >> 8) & 0xFF, (addr >> 16) & 0xFF,
                (addr >> 24) & 0xFF] + list(data)
        lines.append("T " + " ".join("%02X" % v for v in vals))
        rvals = [0x00, 0x00, area & 0xFF, (area >> 8) & 0xFF]
        for mode, rtp, ref in groups:
            if isinstance(ref, str):
                ref = index[ref]
            rvals += [mode, rtp, ref & 0xFF, (ref >> 8) & 0xFF]
        lines.append("R " + " ".join("%02X" % v for v in rvals))
    return "\n".join(lines) + "\n", index


class TestRelParsing(unittest.TestCase):
    def test_area_and_symbol_records(self):
        text, _ = rel_text(
            "t",
            [("_CODE", 6), ("_DATA", 2)],
            [("_entry", 0, 0), ("_state", 0, 1)],
            [(0, 0, bytes([0x21, 0x00, 0x00, 0xC9]), [(0x00, 0x04, 0x00)])],
        )
        obj = modpack.parse_rel(text, "t.rel")
        self.assertEqual([a.name for a in obj.areas], ["_CODE", "_DATA"])
        self.assertEqual(obj.areas[0].size, 6)
        self.assertEqual(len(obj.symbols), 2)
        self.assertEqual(obj.symbols[0].kind, "def")
        self.assertEqual(obj.symbols[0].area, 0)
        self.assertEqual(len(obj.chunks), 1)
        chunk = obj.chunks[0]
        self.assertEqual(chunk.area_index, 0)
        self.assertEqual(chunk.addr, 0)
        self.assertEqual(chunk.data, bytes([0x21, 0x00, 0x00, 0xC9]))
        self.assertEqual(chunk.relocs, [(0x00, 0x04, 0x00)])

    def test_bad_radix_rejected(self):
        with self.assertRaises(modpack.ModError):
            modpack.parse_rel("XH4\n", "t.rel")

    def test_t_without_r_rejected(self):
        with self.assertRaises(modpack.ModError):
            modpack.parse_rel("XL4\nT 00 00 00 00 11\n", "t.rel")



def record():
    return {"binding": 329, "boot": 0x6100, "init": 0x6200,
            "bulk": 0, "bulk_size": 0,
            "endpoints": [{"class": 1, "instance": 0, "version": 1, "flags": 3,
                           "number": 1, "dispatch": 0x6300, "abi": "register"}],
            "dependencies": [{"class": 5, "instance": 0, "number": 2}],
            "publications": [{"name": "/serial/0", "type": 1, "number": 1, "object": 0}]}


class TestNativeDriverBindings(unittest.TestCase):
    def test_binding_round_trip_preserves_all_records_and_identity(self):
        row = record()
        raw = modpack.bound_container(row, GENERATION)
        parsed = modpack.parse_bound(raw)
        self.assertEqual(parsed["generation"], GENERATION)
        self.assertEqual(parsed["binding"], row["binding"])
        self.assertEqual((parsed["boot"], parsed["init"]), (row["boot"], row["init"]))
        self.assertEqual(parsed["endpoints"], [(1, 0, 1, 3 | modpack.EP_REGISTER, 1, 0x6300)])
        self.assertEqual(parsed["dependencies"], [(5, 0, 2)])
        self.assertEqual(parsed["publications"], [("/serial/0", 1, 1, 0)])

    def test_bad_magic_extent_entry_bulk_and_binding_are_refused(self):
        raw = modpack.bound_container(record(), GENERATION)
        for invalid in (b"KMOD" + raw[4:], raw[:-1], raw + bytes(1),
                        raw[:12] + bytes(2) + raw[14:]):
            with self.subTest(header=invalid[:16]), self.assertRaises(modpack.ModError):
                modpack.parse_bound(invalid)
        for fields in ({"boot": 0x4000}, {"bulk": 2, "bulk_size": 8193},
                       {"bulk": 0, "bulk_size": 128}, {"bulk": 1, "bulk_size": 0}):
            with self.subTest(fields=fields), self.assertRaises(modpack.ModError):
                modpack.parse_bound(modpack.bound_container(record() | fields, GENERATION))

    def test_invalid_flags_publication_target_and_padding_are_refused(self):
        original = modpack.bound_container(record(), GENERATION)
        publication = modpack.HEADER_SIZE + modpack.ENDPOINT_SIZE + modpack.DEPENDENCY_SIZE
        for offset, invalid in ((modpack.HEADER_SIZE + 3, 0x80), (publication + 17, 2),
                                (publication + 15, 0x61), (publication + 19, 1)):
            with self.subTest(offset=offset), self.assertRaises(modpack.ModError):
                raw = bytearray(original)
                raw[offset] = invalid
                modpack.parse_bound(raw)

    def test_cli_accepts_checked_metadata_and_rejects_retired_commands(self):
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary) / "serial.mod"
            path.write_bytes(modpack.bound_container(record(), GENERATION))
            cli = [sys.executable, str(ROOT / "tools/modpack.py")]
            for command in ("pack", "plan"):
                result = subprocess.run([*cli, command, str(path)], capture_output=True, text=True)
                self.assertEqual(result.returncode, 1)
                self.assertIn("unknown command", result.stderr)
            result = subprocess.run([*cli, "validate", str(path)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("1 linked endpoint records", result.stdout)
            result = subprocess.run([*cli, "dump", str(path)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(json.loads(result.stdout)["generation"], GENERATION)
