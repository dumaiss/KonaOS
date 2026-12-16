"""Native linked driver metadata, dependency and physical ownership checks."""
from pathlib import Path
import json
import unittest

from tools import modpack, pack_image, romfspack

ROOT = Path(__file__).resolve().parent.parent
SYSTEMS = (("build", "production"), ("build-fs-selftest", "fs"),
           ("build-ns-selftest", "ns"), ("build-ipc-selftest", "ipc"))


class TestCheckedDriverImages(unittest.TestCase):
    def test_selected_metadata_matches_link_and_manifest_order(self):
        for directory, system in SYSTEMS:
            with self.subTest(system=system):
                base = ROOT / directory
                checked = json.loads((base / "konaos.checked.json").read_text())
                plan = json.loads((base / "placement.json").read_text())
                self.assertEqual(plan["system"], system)
                order = checked["driver_order"]
                self.assertEqual(plan["driver_order"], order)
                _, files = romfspack.parse_image((base / "sys/recovery.romfs").read_bytes())
                driver_files = [row for row in files if row["name"].endswith(".mod")]
                self.assertEqual([row["name"] for row in driver_files],
                                 [name + ".mod" for name in order])
                admitted = set()
                for name, file in zip(order, driver_files, strict=True):
                    row = modpack.parse_bound(file["payload"])
                    self.assertEqual(file["payload"], modpack.bound_container(
                        checked["drivers"][name], checked["driver_generation"]))
                    numbers = {endpoint[4] for endpoint in row["endpoints"]}
                    self.assertTrue(all(not number or number in admitted | numbers
                                        for _, _, number in row["dependencies"]))
                    self.assertTrue(admitted.isdisjoint(numbers))
                    admitted.update(numbers)

    def test_contributions_stay_within_disjoint_selected_backing(self):
        for directory, system in SYSTEMS:
            with self.subTest(system=system):
                base = ROOT / directory
                checked = json.loads((base / "konaos.checked.json").read_text())
                plan = json.loads((base / "placement.json").read_text())
                zones = plan["zones"]
                reserved_driver = [name for name in plan["bootstrap"]["reserve"]
                                   if name.startswith("driver_")]
                pages = [page for name in reserved_driver for page in zones[name]["pages"]]
                self.assertEqual(len(pages), len(set(pages)))
                for key, (start, size, zone, kind) in checked["areas"].items():
                    if not key.startswith("drv_") or not size:
                        continue
                    begin, end = zones[zone]["range"]
                    self.assertTrue(begin <= start < start + size <= end, key)
                    self.assertIn(zone, reserved_driver, key)
                pack_image.check_driver_store((base / "sys/recovery.romfs").read_bytes(), checked,
                                              ROOT / "platform/zephyr80/private/memory.inc")
