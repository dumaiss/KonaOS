#!/usr/bin/env python3
"""Bind ledger relocation attribution to the production checked contributions."""
from pathlib import Path
import sys
import unittest

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
sys.path.insert(0, str(HERE))

import ledger_copy_residency as ledger
import perf_os_sdk as perf
from replay import Replay


class TestReferenceExtraction(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        replay = Replay.open("build", "konaos.bin")
        cls.identity = ledger.extend_identity(perf.Identity("zephyr80", replay, None), replay)

    def test_references_bind_bytes_in_checked_code_and_state(self):
        model = self.identity.models["iocfat"]
        references, unresolved = model.references()
        self.assertEqual(unresolved, [])
        state = next(ref for ref in references if ref["kind"] == "data"
                     and ref["target_role"] == "driver_state")
        self.assertEqual(state["site_role"], "driver_file")
        self.assertEqual(self.identity.lookup(model.phys(state["site"]))[0], "driver:iocfat")
        self.assertEqual(self.identity.data_owner(model.phys(state["target"])), "driver:iocfat")

    def test_bulk_and_driver_state_have_distinct_physical_roles(self):
        roles = ledger.Roles("zephyr80", self.identity, {})
        self.assertEqual({roles.of(page) for page in self.identity.zones["driver_cache"]["pages"]}, {"cache"})
        self.assertEqual({roles.of(page) for page in self.identity.zones["driver_state"]["pages"]}, {"driver"})
        self.assertEqual({roles.of(page) for page in self.identity.zones["vfs"]["pages"]}, {"nucleus"})


if __name__ == "__main__":
    unittest.main()
