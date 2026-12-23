"""Build and independently replay the checked native kernel placement profile."""

from pathlib import Path
import uuid

from tests import residency_p3_c1 as c1, system_residency as sr
from tools import kernelplace

STAGE = "p3-c2"
SPEC = sr.ROOT / "tests/target/residency/p3_c2.json"
CONFIG = sr.ROOT / "config/residency.json"


class CheckedFixture(c1.Fixture):
    def __init__(self, out, checked):
        self.checked = checked
        super().__init__(out, image_dir=out / "objects")
        system = checked["contexts"]["system"]["pages"]
        sr.require(system == self.spec["system"] + self.spec["working"],
                   "linked DAT plan differs from mapped fixture backing")

    def views(self):
        view_size = 13
        result = bytearray(super().views())
        for pos, kind in enumerate(("code", "data")):
            binding = self.checked["providers"]["manager"][kind]
            start = 2 + view_size * binding["view"]
            result[pos] = binding["id"]
            result[start:start + view_size] = bytes(binding["prepared"]).ljust(view_size, b"\0")
        return bytes(result)


def boot_establishment(fx):
    z = fx.fresh()
    z.mapper.reset()
    z.phys[:c1.native.PAGE] = fx.image[:c1.native.PAGE]
    z.pc = fx.addr("c2_establish")
    out = []
    while z.pc != fx.addr("c2_established"):
        sr.require(len(out) < 18 and z.tstates < 2000, "boot did not establish the DAT")
        event = c1.native.dat_output(z)
        if event is not None:
            out.append(event)
        z.step()
    pages = fx.checked["contexts"]["system"]["pages"]
    sr.require(out == list(enumerate([*pages, 2])), "boot OUT order or backing differs")
    sr.require(c1.native.hw(z) == c1.native.mirrors(z) == pages + [2],
               "boot hardware and software mirrors differ")
    return {"writes": out, "t": z.tstates}


def working_gate(fx):
    z = fx.fresh()
    z.mapper.io_write(0x800F, 3)
    z.phys[c1.native.DAT + 16] = 3
    z.sp = fx.addr("kos_gate_stack_top")
    initial = c1.native.hw(z)
    fetches = []

    def trace(cpu, page):
        if not fetches or fetches[-1] != (cpu.mapper.dat_bank, page):
            fetches.append((cpu.mapper.dat_bank, page))

    result = fx.run(z, "c2_work_gate", "c2_work_done", hook=trace)
    sr.require(z.hl == 0x2C21 and c1.native.hw(z) == initial,
               "working gate failed to return from the nucleus")
    trace(z, z.mapper.physical(z.pc) >> 13)
    sr.require(fetches == [(1, 0xFF), (0, 0xFF), (0, 0x81), (0, 0xFF), (1, 0xFF)],
               "working root fetched nucleus before selecting system")
    return dict(result, fetches=fetches)


CASES = {
    "boot-establishment": boot_establishment,
    "working-gate": working_gate,
    **{name: c1.CASES[name] for name in (
        "bootstrap", "ready-refusal", "code-data-nesting", "manager-evicted",
        "object-replacement", "copy-restoration", "irq-forced", "nmi-unmapped",
        "working-public-view")},
}


def owner(output):
    path = output / STAGE
    sr.require(not path.is_symlink(), "symlinked placement output")
    return path


def artifact_check(out, rows, plan):
    names = [row["path"] for row in rows]
    required = {"command.log", "libz80core.so", "objects/placement.json",
                "objects/placement.mk", "objects/fixture.ihx", "objects/fixture.map",
                "objects/fixture.checked.json"}
    required.update(f"objects/{name}.{ext}" for name in plan["order"] for ext in ("rel", "lst"))
    sr.require(len(names) == len(set(names)) and required <= set(names),
               "duplicate or missing placement artifact")
    for row in rows:
        sr.checked_file(out, row)


def replay(out):
    fixture = out / "objects"
    plan = sr.read(fixture / "placement.json")
    sr.require(plan == kernelplace.load_plan(CONFIG, "native"), "stale placement plan")
    paths = [fixture / (name + ".rel") for name in plan["order"]]
    checked = kernelplace.verify_link(plan, paths, fixture / "fixture.map", fixture / "fixture.ihx")
    sr.require(checked == sr.read(fixture / "fixture.checked.json"), "linked placement report disagrees")
    fx = CheckedFixture(out, checked)
    mandatory = sr.read(SPEC)["cases"]
    sr.require_cases(mandatory, tuple(CASES))
    return {name: {"status": "pass", **CASES[name](fx)} for name in mandatory}


def build(output):
    home = owner(output)
    home.mkdir(exist_ok=True)
    out = home / ("build-" + uuid.uuid4().hex)
    out.mkdir()
    target = out / "objects"
    log = out / "command.log"
    source, tools = sr.identity(), c1.tool_pins()
    c1.native.run(log, ["make", "KOS_JOBS=1", f"RESIDENCY_OBJDIR={target}",
                         "residency-native-placement"], sr.ROOT, timeout=300)
    c1.native.run(log, ["cc", "-O2", "-Wall", "-Wextra", "-shared", "-fPIC", "-o",
                        str(out / "libz80core.so"), "tests/simcore/z80core.c"], sr.ROOT)
    results = replay(out)
    sr.require_identity(source, sr.identity())
    # Normalize the mapped simulator's tuple results to their serialized form.
    sr.write(out / "RECEIPT.json", {"stage": STAGE, "source": source, "tools": tools,
                                  "cases": list(CASES), "results": results,
                                  "artifacts": sr.artifact_rows(out)})
    receipt = out / "RECEIPT.json"
    artifact_check(out, sr.read(receipt)["artifacts"], sr.read(target / "placement.json"))
    sr.write(home / "LATEST.json", {"build": out.name, "sha256": sr.digest(receipt)})
    return {"stage": STAGE, "build": str(out), "cases": len(results), "status": "pass"}


def verify(output):
    home = owner(output)
    latest = sr.read(home / "LATEST.json")
    out = home / latest["build"]
    sr.require(out.resolve().parent == home.resolve() and not out.is_symlink(),
               "placement build escapes output owner")
    receipt_path = out / "RECEIPT.json"
    sr.require(sr.digest(receipt_path) == latest["sha256"], "stale placement receipt")
    receipt = sr.read(receipt_path)
    sr.require(receipt["stage"] == STAGE, "wrong placement stage")
    sr.require_identity(receipt["source"], sr.identity())
    sr.require(receipt["tools"] == c1.tool_pins(), "stale placement toolchain")
    sr.require_cases(receipt["cases"], tuple(CASES))
    sr.require_cases(list(receipt["results"]), tuple(CASES))
    sr.require(all(row["status"] == "pass" for row in receipt["results"].values()),
               "mandatory placement case failed or skipped")
    plan = kernelplace.load_plan(CONFIG, "native")
    artifact_check(out, receipt["artifacts"], plan)
    results = replay(out)
    sr.require(kernelplace.dump(results) == kernelplace.dump(receipt["results"]),
               "independent placement replay disagrees")
    return {"stage": STAGE, "build": str(out), "cases": len(results), "status": "pass"}
