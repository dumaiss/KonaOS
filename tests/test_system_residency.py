"""Shared identity guards for the native residency runner."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from tests import system_residency as sr


class TestResidencyReceipts(unittest.TestCase):
    def test_retired_feasibility_stage_is_refused_without_writes(self):
        with tempfile.TemporaryDirectory() as temporary:
            output = Path(temporary)
            for stage in ("f0", "f1", "f2", "f3", "f4a", "f4b", "p5", "unknown"):
                with self.subTest(stage=stage):
                    result = subprocess.run(
                        [sys.executable, str(sr.ROOT / "tests/system_residency.py"),
                         "--stage", stage, "--action", "verify", "--output", str(output)],
                        cwd=sr.ROOT, capture_output=True, text=True)
                    self.assertEqual(result.returncode, 1)
                    self.assertIn(f"unsupported stage: {stage}", result.stderr)
            self.assertEqual(list(output.iterdir()), [])

    def test_path_escape_and_changed_artifacts_are_refused(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            artifact = root / "artifact"
            artifact.write_bytes(b"original")
            rows = sr.artifact_rows(root)
            self.assertEqual(sr.checked_file(root, rows[0]), artifact)
            artifact.write_bytes(b"changed!")
            with self.assertRaisesRegex(ValueError, "stale artifact"):
                sr.checked_file(root, rows[0])
            artifact.unlink()
            with self.assertRaisesRegex(ValueError, "missing artifact"):
                sr.checked_file(root, rows[0])
            with self.assertRaisesRegex(ValueError, "escapes"):
                sr.checked_file(root, rows[0] | {"path": "../artifact"})

    def test_missing_duplicate_and_wrong_cases_are_refused(self):
        for cases in (("a",), ("a", "a"), ("b", "c")):
            with self.subTest(cases=cases), self.assertRaisesRegex(ValueError, "mandatory case"):
                sr.require_cases(cases, ("a", "b"))
