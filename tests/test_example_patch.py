"""The system call of the Alteration Guide is a patch: it must still fit."""

import os
import shutil
import subprocess
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))


@unittest.skipUnless(shutil.which("git"), "needs git apply")
class TestExamplePatch(unittest.TestCase):
    def test_free_pages_applies(self):
        # Forwards in a clean tree, backwards where somebody has applied it.
        results = [subprocess.run(
            ["git", "apply", "--check", *way, "docs/examples/free-pages.patch"],
            cwd=ROOT, capture_output=True, text=True)
            for way in ((), ("--reverse",))]
        self.assertIn(0, [result.returncode for result in results],
                      results[0].stderr)


if __name__ == "__main__":
    unittest.main()
