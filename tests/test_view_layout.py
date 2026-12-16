"""Verify the shared field declarations for views and activation records."""
import unittest

from tests.system_residency import read

from tests.system_residency import ROOT


class SharedViewLayout(unittest.TestCase):
    def test_generated_c_and_assembly_match_the_same_layout(self):
        from tools.gen_view_layout import outputs

        for path, expected in outputs(ROOT).items():
            with self.subTest(path=path):
                self.assertEqual(path.read_text(), expected)


    def test_native_limits_share_one_schema(self):
        from tools.gen_view_layout import capacities

        schema = read(ROOT / "kernel/memory/view_layout.json")
        values = capacities(schema)
        self.assertEqual((values["SR_CODE_CAPACITY"], values["SR_DATA_CAPACITY"],
                          values["SR_DATA6_CAPACITY"], values["SR_PINNED_MAX"],
                          values["SR_BOOT_OBJECTS"], values["SR_VIEW_MAX"],
                          values["SR_OBJECT_MAX"]), (6, 2, 3, 11, 13, 13, 47))
        self.assertEqual(tuple(values[name] for name in ("SR_APPLICATION_OBJECTS", "SR_APPLICATION_VIEWS",
                                                        "SR_APPLICATION_ACTIVATIONS", "SR_APPLICATION_ZONES")),
                         (32, 16, 16, 4))
        for name, value in (("SR_GEN_MASK", 15), ("SR_CODE_CAPACITY", 17),
                            ("SR_PINNED_MAX", 20), ("SR_MUTABLE_OBJECTS", 255),
                            ("SR_APPLICATION_OBJECTS", 33), ("SR_ALLOCATOR_TAG", 0x20),
                            ("SR_DATA_CAPACITY", 0)):
            with self.subTest(name=name):
                edited = {"capacities": dict(schema["capacities"], **{name: value})}
                with self.assertRaises(ValueError):
                    capacities(edited)
