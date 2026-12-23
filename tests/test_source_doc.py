"""Focused checks for assembly extraction and production-input selection."""

import importlib.util
from pathlib import Path
import tempfile
import subprocess
import unittest
from unittest.mock import patch

SPEC = importlib.util.spec_from_file_location(
    "source_doc", Path(__file__).resolve().parents[1] / "tools/source_doc.py")
source_doc = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(source_doc)


class SourceDocumentationTests(unittest.TestCase):
    def test_generator_failure_preserves_existing_site(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            output = root / "docs/source-doc"
            output.mkdir(parents=True)
            (output / "index.html").write_text("previous site")
            (root / "tools").mkdir()
            (root / "tools/source-doc.doxyfile").write_text("")
            failed = subprocess.CompletedProcess(["doxygen"], 1, "", "fixture failure")
            with (patch.object(source_doc, "ROOT", root),
                  patch.object(source_doc, "OUTPUT", output),
                  patch.object(source_doc.shutil, "which", return_value="doxygen"),
                  patch.object(source_doc.subprocess, "run", return_value=failed)):
                with self.assertRaisesRegex(RuntimeError, "fixture failure"):
                    source_doc.build("doxygen")
            self.assertEqual((output / "index.html").read_text(), "previous site")
            self.assertEqual(list((root / "docs").glob(".source-doc-*")), [])

    def test_contracts_escape_commands_and_link_to_original_lines(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            path = Path("kernel/example.asm")
            (root / path).parent.mkdir()
            (root / path).write_text(
                "; Routine: nmi@ENTRY\n; Entry: <HL> \\name */\n"
                "entry::\n\tret\n; Routine: second\n; Exit: balanced\nsecond::\n")
            generated, site = root / "inputs", root / "site"
            generated.mkdir()
            with patch.object(source_doc, "ROOT", root):
                self.assertEqual(source_doc.assembly_page(path, generated, site), 2)
            identity = source_doc.page_id(path)
            doc = (generated / f"{identity}.dox").read_text()
            self.assertIn("nmi&#64;ENTRY", doc)
            self.assertIn("&lt;HL&gt; &#92;name *&#47;", doc)
            self.assertIn(f"asm/{identity}.html#L5", doc)
            self.assertNotIn("\tret", doc)
            listing = (site / "asm" / f"{identity}.html").read_text()
            self.assertIn('id="L4"', listing)
            self.assertIn("\tret", listing)

    def test_input_selection_excludes_tests_builds_and_symlinks(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for name in ("kernel/a.c", "kernel/tests/b.c", "kernel/test_c.py",
                         "user/build/generated.h", "UserSoftware/DonkeyKong/a.c",
                         "tools/pack.py", "formats/include/exe.h"):
                path = root / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.touch()
            (root / "kernel/link.c").symlink_to(root / "kernel/a.c")
            with patch.object(source_doc, "ROOT", root):
                self.assertEqual([p.as_posix() for p in source_doc.source_paths()],
                                 ["formats/include/exe.h", "kernel/a.c", "tools/pack.py"])


if __name__ == "__main__":
    unittest.main()
