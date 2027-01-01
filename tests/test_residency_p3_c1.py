"""Evidence admission controls for the native mapped system link."""
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from tests import residency_p3_c1 as c1, system_residency as sr


class EvidenceTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.out = self.root / c1.STAGE / "build-control"
        self.out.mkdir(parents=True)
        self.receipt = self.out / "RECEIPT.json"
        self.source = {"fixture": "source"}
        self.tools = {"cc": "fixture"}
        self.cases = c1.mandatory()
        names = ["fixture.ihx", "fixture.map", "libz80core.so", "command.log", "objects/xmem.lst"]
        names += [f"objects/{name}.rel" for name in c1.OBJECTS]
        for name in names:
            artifact = self.out / name
            artifact.parent.mkdir(exist_ok=True)
            artifact.write_text(name + "\n")
        self.artifacts = sr.artifact_rows(self.out)

    def seal(self, **fields):
        receipt = dict(stage=c1.STAGE, source=self.source, tools=self.tools, cases=self.cases,
                       artifacts=self.artifacts,
                       results={name: {"status": "pass"} for name in self.cases}, areas={})
        receipt.update(fields)
        sr.write(self.receipt, receipt)
        sr.write(self.out.parent / "LATEST.json",
                 {"build": self.out.name, "sha256": sr.digest(self.receipt)})

    def check(self, reason, *, rehearsed=False):
        with patch.object(sr, "identity", return_value=self.source), \
             patch.object(c1, "tool_pins", return_value=self.tools), \
             patch.object(c1, "replay") as replay:
            replay.return_value = ({name: {"status": "pass"} for name in self.cases}, {})
            with self.assertRaisesRegex(ValueError, reason):
                c1.verify(self.root)
            if rehearsed:
                replay.assert_called_once_with(self.out)
            else:
                replay.assert_not_called()

    def test_stale_source_and_receipt(self):
        self.seal(source={})
        self.check("stale source")
        self.seal()
        self.receipt.write_text("{}\n")
        self.check("stale native receipt")

    def test_missing_extra_and_duplicate_cases(self):
        for names in (self.cases[1:], self.cases + ["other"], self.cases + self.cases[-1:]):
            with self.subTest(names=names):
                self.seal(cases=names)
                self.check("missing, duplicate or unsupported")

    def test_missing_listed_and_omitted_artifacts(self):
        for omitted in ("fixture.ihx", "objects/xmem.lst"):
            with self.subTest(omitted=omitted):
                self.seal(artifacts=[row for row in self.artifacts if row["path"] != omitted])
                self.check("missing mandatory link artifact")
        self.seal()
        (self.out / "fixture.map").unlink()
        self.check("missing artifact")

    def test_tampered_artifact_and_skipped_result(self):
        self.seal()
        target = self.out / "fixture.map"
        target.write_text("tampered\n")
        self.check("stale artifact")
        target.write_text("fixture.map\n")
        self.seal(results={self.cases[0]: {"status": "skipped"}})
        self.check("missing, duplicate or unsupported")
        full = {name: {"status": "pass"} for name in self.cases}
        self.seal(results=dict(full, **{self.cases[0]: {"status": "skipped"}}))
        self.check("mandatory result failed or skipped")
        self.seal(results=dict(full, **{self.cases[0]: {"status": "pass", "t": 999}}))
        self.check("replay disagrees", rehearsed=True)


if __name__ == "__main__":
    unittest.main()
