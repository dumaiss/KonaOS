"""Check the standalone process fixture against actual linked boot data."""

from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from tests.required import require
from tests.target.process_fixture import check_layout
from tests.test_pack_image import make_ihx, ihx_record

FIXTURE = Path(__file__).resolve().parents[1] / "build-process-test" / "process_test"


@require(FIXTURE.with_suffix(".ihx").is_file(), "make process_test builds the fixture")
class TestProcessFixtureLayout(unittest.TestCase):
    """Preserve the valid fixture and reject consistent destination aliases."""

    def setUp(self):
        self.map = FIXTURE.with_suffix(".map")
        self.ihx = FIXTURE.with_suffix(".ihx")
        self.memory = check_layout.parse_ihx(self.ihx.read_text(), top=0x80000)
        _, self.symbols = check_layout.parse_map(self.map.read_text())

    def test_linked_six_page_fixture(self):
        _, copies = check_layout.checked_layout(self.map, self.ihx)
        self.assertEqual(set(copies.values()), {0x80, 0x81, 0x82, 0x83, 0x84, 0x86, 0x8B, 0x8C, 0xFF})

    def test_consistent_destination_changes_refuse(self):
        table = self.symbols["copy_table"]
        seed = self.symbols["final_image"]
        page = self.memory[table]
        for destination, message in ((0x82, "duplicate.*destination"),
                                     (0x40, "destination.*SRAM"),
                                     (0x85, "reserve list")):
            with self.subTest(destination=destination):
                altered = dict(self.memory)
                altered.update({table + 1: destination, seed + page: destination,
                                seed + 8 + page: destination})
                with TemporaryDirectory() as scratch:
                    path = Path(scratch) / "altered.ihx"
                    low = make_ihx(((at, [b]) for at, b in sorted(altered.items()) if at < 65536), eof=False)
                    high = make_ihx((at - 65536, [b]) for at, b in sorted(altered.items()) if at >= 65536)
                    path.write_text(low + ihx_record(0, [0, 1], 4) + "\n" + high)
                    with self.assertRaisesRegex(check_layout.LayoutError, message):
                        check_layout.checked_layout(self.map, path)
