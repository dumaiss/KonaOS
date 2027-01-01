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


    def test_private_rows_and_loader_tail(self):
        from tools.gen_view_layout import outputs

        asm = outputs(ROOT)[ROOT / "kernel/memory/view_layout.inc"]
        fields = dict(line.split(" = ") for line in asm.splitlines() if " = " in line)
        for name, expected in dict(LOCAL_VIEW_SIZE=12, LOCAL_ACT_SIZE=3, TABLE_SIZE=10,
                                   SHM_SIZE=14, PROC_CHANNELS=156, PROC_LOAD_BASE=220,
                                   PROC_LOAD_PHASE=250, PROC_LOAD_OWNED=251, PROC_LOAD_FAILED=252,
                                   PROC_OBJECT_PAGE=253, PROC_OBJECT_SLOT=254,
                                   PROC_CHANNEL_CURSOR=255, PROC_SIZE=256).items():
            self.assertEqual(int(fields[name]), expected, name)
        self.assertEqual(32 * (16 * (12 + 3) + 16), 8192)
        self.assertEqual(9 * 32 * 26 + 704, 8192)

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
                            ("SR_DATA_CAPACITY", 0), ("SR_TABLES_PER_PAGE", 10),
                            ("SR_TABLE_PAGES", 3), ("SR_PUBLICATIONS", 17),
                            ("SR_LOCAL_CHANNELS", 32)):
            with self.subTest(name=name):
                edited = {"capacities": dict(schema["capacities"], **{name: value})}
                with self.assertRaises(ValueError):
                    capacities(edited)
