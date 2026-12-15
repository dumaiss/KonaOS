"""Exercise kernel placement against the real linked native objects."""

from copy import deepcopy
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from tests import residency_p3_c2 as c2, system_residency as sr
from tools import kernelplace as kp


class DeclarationTests(unittest.TestCase):
    def config(self, change):
        data = sr.read(c2.CONFIG)
        change(data["kernel"], data["kernel"]["profiles"]["native"])
        with tempfile.TemporaryDirectory() as directory:
            config = Path(directory) / "residency.json"
            config.write_text(json.dumps(data))
            return kp.load_plan(config, "native")

    def test_repeat_object_declaration(self):
        with self.assertRaisesRegex(kp.PlacementError, "duplicate placement declaration"):
            self.config(lambda _, p: p["objects"].append(p["objects"][0]))

    def test_primary_class_drives_compiler_code(self):
        plan = kp.load_plan(c2.CONFIG, "native")
        self.assertEqual(plan["objects"]["xmem"]["compile"]["code"], "_MANAGER")
        with self.assertRaisesRegex(kp.PlacementError, "derived from the primary placement class"):
            self.config(lambda k, _: k["objects"]["xmem"].update(place="metadata"))

    def test_missing_nucleus_mapping(self):
        with self.assertRaisesRegex(kp.PlacementError, "absent DAT slot 1"):
            self.config(lambda _, p: p["contexts"]["working"].update(map={"1": None}))

    def test_replaced_nucleus_mapping(self):
        with self.assertRaisesRegex(kp.PlacementError, "protected DAT slot 2"):
            self.config(lambda _, p: p["contexts"]["irq"]["map"].update({"2": 0x94}))

    def test_replaced_common_mapping(self):
        with self.assertRaisesRegex(kp.PlacementError, "protected DAT slot 15"):
            self.config(lambda _, p: p["contexts"]["working"].update(map={"15": 0xFA}))

    def test_working_slots_are_preserved_by_system_remaps(self):
        with self.assertRaisesRegex(kp.PlacementError, "working application slots 9-10"):
            self.config(lambda _, p: p["contexts"]["manager"]["map"].update({"9": 0x81}))

    def test_platform_nucleus_backing_is_mandatory(self):
        with self.assertRaisesRegex(kp.PlacementError, "platform nucleus backing"):
            self.config(lambda k, _: k["zones"]["nucleus"].update(pages=[0x82, 0x81]))


class LinkedTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        build_parent = sr.ROOT / "build"
        build_parent.mkdir(exist_ok=True)
        scratch = os.environ.get("KOS_KERNELPLACE_FIXTURE")
        cls.tmp = tempfile.TemporaryDirectory(dir=scratch or build_parent)
        cls.output = Path(cls.tmp.name)
        cls.fixture = Path(scratch) if scratch else cls.output / "native"
        if not scratch:
            subprocess.run(["make", "KOS_JOBS=1", f"RESIDENCY_OBJDIR={cls.fixture}",
                            "residency-native-placement"], cwd=sr.ROOT, check=True)
        cls.plan = sr.read(cls.fixture / "placement.json")
        cls.paths = [cls.fixture / (name + ".rel") for name in cls.plan["order"]]

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def verify(self, *, plan=None, paths=None, link=None):
        if link is None:
            link = self.fixture / "fixture"
        objects = paths if paths is not None else self.paths
        if plan is None:
            return kp.verify_link(self.plan, objects, link.with_suffix(".map"), link.with_suffix(".ihx"))
        # Deliberately inject a resolved policy to exercise graph checks below the
        # authoritative-plan boundary. The boundary itself is tested separately.
        return kp._verify_resolved(plan, objects, link.with_suffix(".map"), link.with_suffix(".ihx"))

    def extra(self, body, *, mode="linked", area="_CODE"):
        folder = Path(tempfile.mkdtemp(dir=self.output))
        source = folder / "negative.asm"
        source.write_text(f".module negative\n.area {area}\n" + body + "\n")
        obj = source.with_suffix(".rel")
        subprocess.run(["sdasz80", "-plosgff", "-o", str(obj), str(source)],
                       cwd=sr.ROOT, check=True, capture_output=True)
        plan = deepcopy(self.plan)
        plan["objects"]["negative"] = {"place": plan["sections"][area]["zone"], "sections": [area]}
        plan["order"].append("negative")
        paths = self.paths + [obj]
        link = folder / "negative"
        if mode == "linked":
            kp._link_resolved(plan, paths, link.with_suffix(".ihx"), "sdldz80")
        return plan, paths, link

    def authoritative_case(self, change):
        """Re-derive a test policy from a separate source declaration."""
        directory = Path(tempfile.mkdtemp(dir=self.output))
        config = directory / "residency.json"
        declaration = sr.read(c2.CONFIG)
        kernel = declaration["kernel"]
        change(kernel, kernel["profiles"]["native"])
        config.write_text(json.dumps(declaration))
        return config, kp.load_plan(config, "native")

    def test_root_data_must_be_visible_in_the_entry_context(self):
        config, plan = self.authoritative_case(
            lambda kernel, _: kernel["objects"]["p3_c2"].update(data=["peer"]))
        with self.assertRaisesRegex(kp.PlacementError, r"c2_establish: root DATA .*peer.* absent"):
            kp.verify_link(plan, self.paths, self.fixture / "fixture.map",
                           self.fixture / "fixture.ihx", config=config)

    def test_gate_cannot_inherit_data_from_the_callers_old_bank(self):
        def change(kernel, profile):
            profile["zones"] = {"working_test": {"range": [0x6000, 0x8000], "pages": [147]}}
            kernel["objects"]["p3_c2"]["data"] = ["working_test"]
            profile["roots"] = [root for root in profile["roots"] if root["symbol"] != "c2_establish"]

        config, plan = self.authoritative_case(change)
        self.assertTrue(kp.visible(plan, "working_test", plan["contexts"]["working"]))
        self.assertFalse(kp.visible(plan, "working_test", plan["contexts"]["system"]))
        with self.assertRaisesRegex(kp.PlacementError, r"c2_work_gate.*lacks DATA .*working_test"):
            kp.verify_link(plan, self.paths, self.fixture / "fixture.map",
                           self.fixture / "fixture.ihx", config=config)

    def test_public_link_and_check_refuse_edited_plan_without_output(self):
        for variant in ("context", "input hashes"):
            with self.subTest(variant=variant):
                edited = deepcopy(self.plan)
                if variant == "context":
                    edited["contexts"]["copy"]["pages"][2] = 150
                    self.assertEqual(edited["inputs"], self.plan["inputs"])
                else:
                    edited["inputs"] = dict.fromkeys(edited["inputs"], "0" * 64)
                plan = self.output / "edited.json"
                plan.write_text(kp.dump(edited))
                inputs = self.paths + [self.fixture / "fixture.map", self.fixture / "fixture.ihx"]
                before = {path: (kp.sha(path), path.stat().st_mtime_ns) for path in inputs}
                for action in ("check", "link"):
                    output = self.output / (action + ".unchanged")
                    output.write_text("preserve previous output\n")
                    args = [sys.executable, str(kp.ROOT / "tools/kernelplace.py"), action, str(plan),
                            "--output", str(output)]
                    if action == "check":
                        args += ["--map", str(inputs[-2]), "--hex", str(inputs[-1])]
                    else:
                        args += ["--linker", str(self.output / "unexpected-linker")]
                    result = subprocess.run([*args, "--objects", *(str(path) for path in self.paths)],
                                            cwd=sr.ROOT, capture_output=True, text=True)
                    self.assertEqual(result.returncode, 1)
                    self.assertIn("stale or edited placement plan", result.stderr)
                    self.assertEqual(output.read_text(), "preserve previous output\n")
                    self.assertFalse(output.with_suffix(output.suffix + ".tmp").exists())
                self.assertEqual(before, {p: (kp.sha(p), p.stat().st_mtime_ns) for p in inputs})

    def test_plan_is_stale_when_authoritative_declaration_changes(self):
        config, plan = self.authoritative_case(lambda *_: None)
        config.write_text(config.read_text() + "\n")
        with self.assertRaisesRegex(kp.PlacementError, "stale or edited placement plan"):
            kp.verify_link(plan, self.paths, self.fixture / "fixture.map",
                           self.fixture / "fixture.ihx", config=config)

    def test_unclassified_encoded_transfers_are_refused(self):
        for code in (".db 0xC3,0x00,0x60",
                     ".globl _kos_xmem_system_manage\n.db 0xC3\n.dw _kos_xmem_system_manage"):
            with self.subTest(code=code):
                plan, paths, link = self.extra("negative_probe::\n" + code)
                with self.assertRaisesRegex(kp.PlacementError, "undeclared data directive"):
                    self.verify(plan=plan, paths=paths, link=link)

    def test_encoded_cross_window_branch_is_checked_after_classification(self):
        plan, paths, link = self.extra(".globl _kos_xmem_system_manage\n"
                                       "negative_probe::\n.db 0xC3\n.dw _kos_xmem_system_manage")
        module = kp.read_objects(plan, paths)["negative"]
        area = next(i for i, row in enumerate(module.areas) if row[0] == "_CODE")
        key = "negative:_CODE:0x0"
        plan["code_data"][key] = {"kind": "jump", "target": "_kos_xmem_system_manage",
                                  "contexts": ["system"],
                                  "identity": kp.code_data_identity(module, area, 0, 1)}
        plan["code_data"]["negative:_CODE:0x1"] = {
            "kind": "operand", "identity": kp.code_data_identity(module, area, 1, 2)}
        with self.assertRaisesRegex(kp.PlacementError, r"negative_probe.*cross-window jump"):
            self.verify(plan=plan, paths=paths, link=link)
        plan["code_data"][key]["kind"] = "literal"
        with self.assertRaisesRegex(kp.PlacementError, "unowned encoded branch operand"):
            self.verify(plan=plan, paths=paths, link=link)

    def pending_native(self):
        """Admit only the test's deliberate residuals over the checked fixture."""
        report = self.verify()
        return {"edges": {}, "writers": {},
                "register": {r["operand"]: [r["opcode"], r["identity"]]
                             for r in report["indirect_sites"]},
                "pointers": {r["operand"]: [r[key] for key in
                                            ("symbol", "addend", "target_zone", "mode", "width")]
                             for r in report["indirect_candidates"]}}

    def test_stack_based_return_rejects_entry_past_pop(self):
        for label in ("return_word", "cleanup"):
            with self.subTest(label=label):
                plan, paths, link = self.extra(
                    f"jp {label}\nreturn_word:\npop hl\ncleanup:\ninc sp\njp (hl)\n")
                modules = kp.read_objects(plan, paths)
                defs = kp.inspect_objects(plan, modules)
                areas, symbols = kp.mapcheck.parse_map(link.with_suffix(".map").read_text())
                extents = kp.contributions(plan, modules, areas)
                image = kp.ihx.parse_ihx(link.with_suffix(".ihx").read_text(), top=0x100000)
                rows = {path.stem: kp.instruction_rows(modules[path.stem], path.with_suffix(".lst"), extents)
                        for path in paths}
                listings = {name: row[0] for name, row in rows.items()}
                starts = {extents[name, area].address(at): extents[name, area]
                          for name, listing in listings.items() for area, at in listing}
                transfers = [row for row in kp.indirect_sites(modules, extents, listings)
                             if row["object"] == "negative"]
                classified = [item for n, row in rows.items()
                              for item in kp.classify_code_data(plan, modules[n], extents, row)]
                literals, switches, guarded = kp.code_data_ranges(classified)
                self.assertEqual(kp.register_returns(modules, extents, {n: row[2] for n, row in rows.items()},
                                                     transfers, guarded), {transfers[0]["site"]})
                new_edges = lambda: kp.check_edges(plan, modules, defs, extents, symbols, image,
                                                   listings, literals, starts, switches, guarded)
                if label == "cleanup":
                    with self.assertRaisesRegex(kp.PlacementError, "bypasses switch guard"):
                        new_edges()
                else:
                    new_edges()

    def check_pending(self, plan, paths, link, pending):
        plan["pending"] = ["test incomplete binding"]
        return kp._verify_resolved(plan, paths, link.with_suffix(".map"), link.with_suffix(".ihx"),
                                   pending=pending)

    def test_pending_crossing_pins_linked_destination_zone(self):
        pending = self.pending_native()
        pending["edges"]["negative:_CODE:0x1"] = ["call", "_PENDING_TARGET", 0, "before"]
        for zone, base, page in (("before", 0x66000, 0xAC), ("moved", 0x76000, 0xAD)):
            with self.subTest(zone=zone):
                plan, paths, link = self.extra("call pending_target\nret\n"
                                               ".area _PENDING_TARGET\npending_target::\nret",
                                               mode="unlinked")
                plan["zones"][zone] = {"range": [base, base + 8192], "slots": [3],
                                       "pages": [page], "banks": ["system"]}
                plan["objects"]["negative"]["sections"].append("_PENDING_TARGET")
                plan["sections"]["_PENDING_TARGET"] = {"zone": zone, "role": "code", "base": base}
                kp._link_resolved(plan, paths, link.with_suffix(".ihx"), "sdldz80")
                if zone == "before":
                    self.check_pending(plan, paths, link, pending)
                else:
                    with self.assertRaisesRegex(kp.PlacementError, r"_PENDING_TARGET \[moved\].*cross-window call"):
                        self.check_pending(plan, paths, link, pending)

    def test_pending_code_pointer_pins_linked_encoding_and_width(self):
        pending = self.pending_native()
        pending["pointers"]["negative:_CODE:0x1"] = ["c2_fixed", 0, "nucleus", kp.exeplace.R_SYM, 2]
        plan, paths, link = self.extra(".globl c2_fixed\nld hl,#c2_fixed\nret")
        self.check_pending(plan, paths, link, pending)
        for relocation in ("<", ">"):
            with self.subTest(relocation=relocation):
                plan, paths, link = self.extra(f".globl c2_fixed\nld a,#{relocation}c2_fixed\nret")
                with self.assertRaisesRegex(kp.PlacementError, "pending CODE pointers differ"):
                    self.check_pending(plan, paths, link, pending)

    def test_vector_template_has_checked_linked_jump_and_directive_identity(self):
        report = self.verify()
        edge = next(e for e in report["edges"] if "_kos_view_vector" in e["edge"])
        self.assertEqual(edge["kind"], "jump")
        self.assertIn("kos_view_entry", edge["edge"])
        target = next(r for r in report["roots"] if r["symbol"] == "kos_view_entry")
        self.assertEqual(edge["target"], target["address"])
        self.assertEqual(len(report["code_data"]), 6)
        plan = deepcopy(self.plan)
        plan["code_data"]["view_ops:_CODE:0x1"]["identity"] = "0" * 64
        with self.assertRaisesRegex(kp.PlacementError, "changed executable-area directive"):
            self.verify(plan=plan)

    def test_template_and_asynchronous_root_require_all_declared_contexts(self):
        plan = deepcopy(self.plan)
        template = plan["code_data"]["view_ops:_CODE:0x0"]
        template.pop("contexts")
        with self.assertRaisesRegex(kp.PlacementError, "declare valid execution contexts"):
            self.verify(plan=plan)
        template["contexts"] = "all"
        root = next(root for root in plan["roots"] if root["symbol"] == "kos_view_entry")
        root["contexts"] = ["working"]
        with self.assertRaisesRegex(kp.PlacementError, "asynchronous root omits execution contexts"):
            self.verify(plan=plan)
        root.pop("kind")
        with self.assertRaisesRegex(kp.PlacementError, "target root omits template execution contexts"):
            self.verify(plan=plan)

    def test_working_code_window_cannot_inherit_nucleus_backing(self):
        with tempfile.TemporaryDirectory(dir=self.output) as directory:
            root = Path(directory)
            source = root / "working_peer.asm"
            source.write_text(".module working_peer\n.area _WORKING_PEER\n.globl c2_fixed\n"
                              "working_peer::\ncall c2_fixed\nret\n")
            obj = source.with_suffix(".rel")
            subprocess.run(["sdasz80", "-plosgff", "-o", str(obj), str(source)],
                           cwd=sr.ROOT, check=True, capture_output=True)
            plan = deepcopy(self.plan)
            plan["zones"]["working_peer"] = {"range": [0x56000, 0x58000], "slots": [3],
                                               "pages": [147], "banks": ["working"]}
            plan["sections"]["_WORKING_PEER"] = {"zone": "working_peer", "role": "code", "base": 0x56000}
            plan["objects"]["working_peer"] = {"place": "working_peer", "sections": ["_WORKING_PEER"]}
            plan["order"].append("working_peer")
            paths = self.paths + [obj]
            link = root / "working_peer"
            kp._link_resolved(plan, paths, link.with_suffix(".ihx"), "sdldz80")
            with self.assertRaisesRegex(kp.PlacementError, r"working_peer.*\[nucleus\].*cross-window call"):
                self.verify(plan=plan, paths=paths, link=link)

    def test_image_linker_checks_device_and_acceptance_symbol_exclusions(self):
        plan, paths, link = self.extra("_ioc_forbidden::\nret")
        with self.assertRaisesRegex(kp.mapcheck.MapError, "static IOC symbol _ioc_forbidden"):
            self.verify(plan=plan, paths=paths, link=link)
        plan, paths, link = self.extra("_m4_selftest_forbidden::\nret")
        self.verify(plan=plan, paths=paths, link=link)
        with self.assertRaisesRegex(kp.mapcheck.MapError, "acceptance symbol _m4_selftest_forbidden"):
            kp._verify_resolved(plan, paths, link.with_suffix(".map"), link.with_suffix(".ihx"),
                                production_image=True)

    def test_c_initializer_boundary_keeps_its_planned_base_when_empty(self):
        plan, paths, link = self.extra("empty_initializer::\n.area _GSFINAL\nret",
                                       mode="unlinked", area="_GSINIT")
        plan["objects"]["negative"]["sections"].append("_GSFINAL")
        plan["packed"]["_GSINIT"] = [["_GSFINAL", 1]]
        kp._link_resolved(plan, paths, link.with_suffix(".ihx"), "sdldz80")
        _, symbols = kp.mapcheck.parse_map(link.with_suffix(".map").read_text())
        self.assertEqual(symbols["l__GSINIT"], 0)
        self.assertEqual(symbols["empty_initializer"], symbols["s__GSFINAL"])

    def declare_literals(self, plan, paths, link):
        modules = kp.read_objects(plan, paths)
        areas, _ = kp.mapcheck.parse_map(link.with_suffix(".map").read_text())
        extents = kp.contributions(plan, modules, areas)
        obj = paths[-1]
        module = modules[obj.stem]
        _, directives, _ = kp.instruction_rows(module, obj.with_suffix(".lst"), extents)
        for (area, offset), size in directives.items():
            site = f"{module.name}:{extents[module.name, area].name}:{offset:#x}"
            plan["code_data"][site] = {
                "kind": "literal", "identity": kp.code_data_identity(module, area, offset, size)
            }

    def test_reviewed_numeric_and_relocated_literal_transfers_are_refused(self):
        body = """.globl _kos_xmem_system_manage
negative_probe::
    call hidden_numeric
    call hidden_relocated
    ret
hidden_numeric:
    .db 0, 0xC3, 0, 0x60
hidden_relocated:
    .db 0, 0xCD
    .dw _kos_xmem_system_manage
    ret
"""
        plan, paths, link = self.extra(body)
        self.declare_literals(plan, paths, link)
        with self.assertRaisesRegex(kp.PlacementError, r"direct call targets non-executable literal"):
            self.verify(plan=plan, paths=paths, link=link)

    def test_relative_interior_entry_into_literal_is_refused(self):
        for jump in ("jr hidden+1", "jr z,hidden+1", "djnz hidden+1"):
            with self.subTest(jump=jump):
                plan, paths, link = self.extra(f"negative_probe::\n{jump}\nret\nhidden::\n.db 0,0,0")
                self.declare_literals(plan, paths, link)
                with self.assertRaisesRegex(kp.PlacementError, "relative branch targets non-executable literal"):
                    self.verify(plan=plan, paths=paths, link=link)

    def test_absolute_interior_entry_into_literal_is_refused(self):
        plan, paths, link = self.extra("negative_probe::\njp hidden+1\nret\nhidden::\n.db 0,0,0")
        self.declare_literals(plan, paths, link)
        with self.assertRaisesRegex(kp.PlacementError, "direct jump targets non-executable literal"):
            self.verify(plan=plan, paths=paths, link=link)

    def test_root_at_literal_is_refused(self):
        plan, paths, link = self.extra("negative_probe::\nret\nhidden::\n.db 0,0,0")
        self.declare_literals(plan, paths, link)
        plan["roots"].append({"symbol": "hidden", "context": "system"})
        with self.assertRaisesRegex(kp.PlacementError, "hidden: root targets non-executable literal"):
            self.verify(plan=plan, paths=paths, link=link)

    def test_declared_gate_cannot_target_a_literal(self):
        body = """.globl hidden
negative_probe::
    call hidden
    ret
.area _C1_PEER
    ret
hidden::
    .db 0,0,0
"""
        plan, paths, link = self.extra(body, mode="objects")
        plan["objects"]["negative"]["sections"].append("_C1_PEER")
        kp._link_resolved(plan, paths, link.with_suffix(".ihx"), "sdldz80")
        self.declare_literals(plan, paths, link)
        module = kp.read_objects(plan, paths)["negative"]
        code = next(i for i, area in enumerate(module.areas) if area[0] == "_CODE")
        operand = next(r for r in module.relocations if (r["source_area"], r["offset"]) == (code, 1))
        target_table = module.symbols if operand["mode"] & kp.exeplace.R_SYM else module.areas
        plan["gates"].append({"object": "negative", "area": "_CODE", "site": 1,
                              "target": target_table[operand["index"]][0],
                              "entry": "system", "transfer": "peer",
                              "return": "system", "identity": kp.native_identity(module, code),
                              "contract": "Fixture gate", "stack": "fixed", "clobbers": "none"})
        with self.assertRaisesRegex(kp.PlacementError, "direct call targets non-executable literal"):
            self.verify(plan=plan, paths=paths, link=link)

    def test_only_unconditional_transfers_terminate_literal_fallthrough(self):
        for predecessor in ("nop", "halt", "ret nz", "jr nz,exit", "jp nz,exit", "ret\n.ds 1"):
            with self.subTest(predecessor=predecessor):
                plan, paths, link = self.extra(f"negative_probe::\n{predecessor}\n.db 0\nexit:\nret")
                self.declare_literals(plan, paths, link)
                with self.assertRaisesRegex(kp.PlacementError, "executable fallthrough into literal"):
                    self.verify(plan=plan, paths=paths, link=link)
        for predecessor in ("ret", "reti", "jr exit", "jp exit", "jp (hl)", "jp (ix)"):
            with self.subTest(predecessor=predecessor):
                plan, paths, link = self.extra(f"positive_probe::\n{predecessor}\n.db 0xC3,0,0x60\n.db 0xCD\nexit:\nret")
                self.declare_literals(plan, paths, link)
                report = self.verify(plan=plan, paths=paths, link=link)
                self.assertEqual(sum(r["site"].startswith("negative:") for r in report["code_data"]), 2)

    def test_literal_relocations_must_target_non_executable_data(self):
        for target in ("_kos_xmem_system_manage", "sr_system_ready"):
            body = f".globl {target}\nnegative_probe::\nret\n.dw {target}"
            plan, paths, link = self.extra(body)
            self.declare_literals(plan, paths, link)
            if target.startswith("_kos"):
                with self.assertRaisesRegex(kp.PlacementError, "literal contains a relocation to executable"):
                    self.verify(plan=plan, paths=paths, link=link)
            else:
                report = self.verify(plan=plan, paths=paths, link=link)
                self.assertTrue(any(e["kind"] == "data" and e["edge"].startswith("negative:negative_probe")
                                    for e in report["edges"]))

    def test_direct_and_relative_entry_into_terminator_operand_is_refused(self):
        for branch in ("jp hidden+1", "jr hidden+1", "djnz hidden+1"):
            with self.subTest(branch=branch):
                body = f"negative_probe::\n{branch}\nhidden:\njr exit\n.db 0xC3,0,0x60,0\nexit:\nret"
                plan, paths, link = self.extra(body)
                self.declare_literals(plan, paths, link)
                with self.assertRaisesRegex(kp.PlacementError, "not an instruction start"):
                    self.verify(plan=plan, paths=paths, link=link)

    def test_direct_target_at_instruction_operand_is_refused_without_literal(self):
        body = "negative_probe::\njp hidden+1\nhidden:\nld a,#0xC3\nnop\nld h,b\nret"
        plan, paths, link = self.extra(body)
        with self.assertRaisesRegex(kp.PlacementError, "direct jump target .*not an instruction start"):
            self.verify(plan=plan, paths=paths, link=link)

    def test_root_at_instruction_operand_is_refused(self):
        body = "negative_probe::\nld a,#0\nret\ninterior == negative_probe+1"
        plan, paths, link = self.extra(body)
        _, symbols = kp.mapcheck.parse_map(link.with_suffix(".map").read_text())
        self.assertEqual(symbols["interior"], symbols["negative_probe"] + 1)
        plan["roots"].append({"symbol": "interior", "context": "system"})
        with self.assertRaisesRegex(kp.PlacementError, "interior: root target .*not an instruction start"):
            self.verify(plan=plan, paths=paths, link=link)

    def test_encoded_and_gated_targets_must_be_instruction_starts(self):
        suffix = "hidden:\nld a,#0\nret\ninterior == hidden+1"
        plan, paths, link = self.extra("negative_probe::\n.db 0xC3\n.dw interior\n" + suffix)
        self.declare_literals(plan, paths, link)
        plan["code_data"]["negative:_CODE:0x0"].update(kind="jump", target="interior")
        plan["code_data"]["negative:_CODE:0x1"]["kind"] = "operand"
        with self.assertRaisesRegex(kp.PlacementError, "direct jump target .*not an instruction start"):
            self.verify(plan=plan, paths=paths, link=link)

        plan, paths, link = self.extra("negative_probe::\ncall interior\nret\n.area _C1_PEER\nnop\n" + suffix,
                                       mode="objects")
        plan["objects"]["negative"]["sections"].append("_C1_PEER")
        kp._link_resolved(plan, paths, link.with_suffix(".ihx"), "sdldz80")
        modules = kp.read_objects(plan, paths)
        areas, symbols = kp.mapcheck.parse_map(link.with_suffix(".map").read_text())
        extents = kp.contributions(plan, modules, areas)
        boot_object = next(path for path in paths if path.stem == "view_boot")
        instructions, _, _ = kp.instruction_rows(modules["view_boot"], boot_object.with_suffix(".lst"), extents)
        boot_starts = {extents["view_boot", area].address(offset) for area, offset in instructions}
        self.assertIn(symbols["interior"] & 0xFFFF, boot_starts)
        module = modules["negative"]
        code = next(i for i, row in enumerate(module.areas) if row[0] == "_CODE")
        row = next(r for r in module.relocations if (r["source_area"], r["offset"]) == (code, 1))
        target = (module.symbols if row["mode"] & kp.exeplace.R_SYM else module.areas)[row["index"]][0]
        plan["gates"].append({"object": "negative", "area": "_CODE", "site": 1, "target": target,
                              "entry": "system", "transfer": "peer", "return": "system",
                              "identity": kp.native_identity(module, code), "contract": "Fixture gate",
                              "stack": "fixed", "clobbers": "none"})
        with self.assertRaisesRegex(kp.PlacementError, "direct call target .*not an instruction start"):
            self.verify(plan=plan, paths=paths, link=link)

    def test_literal_data_addend_cannot_launder_a_code_address(self):
        _, symbols = kp.mapcheck.parse_map((self.fixture / "fixture.map").read_text())
        for destination in ("c1_reset", "_kos_dat_running"):
            with self.subTest(destination=destination):
                delta = symbols[destination] - symbols["c1_payload"]
                body = f".globl c1_payload\nnegative_probe::\nret\n.dw c1_payload{delta:+#x}"
                plan, paths, link = self.extra(body)
                self.declare_literals(plan, paths, link)
                with self.assertRaisesRegex(kp.PlacementError, "literal contains a relocation to executable code"):
                    self.verify(plan=plan, paths=paths, link=link)

    def test_literal_relocations_accept_data_bounds_and_other_literals(self):
        body = """.globl c1_payload, irq_isr_stack_top
negative_probe::
    ret
    .dw c1_payload+1
    .dw irq_isr_stack_top
    .dw neighbor
neighbor::
    .db 42
"""
        plan, paths, link = self.extra(body)
        self.declare_literals(plan, paths, link)
        report = self.verify(plan=plan, paths=paths, link=link)
        _, symbols = kp.mapcheck.parse_map(link.with_suffix(".map").read_text())
        rows = [e for e in report["edges"] if e["edge"].startswith("negative:")]
        self.assertEqual([(e["kind"], e["target"]) for e in rows],
                         [("data", symbols["c1_payload"] + 1),
                          ("data", symbols["irq_isr_stack_top"]),
                          ("data", symbols["neighbor"])])
        self.assertEqual(symbols["sr_system_bootstrap"], symbols["irq_isr_stack_top"])

    def test_identity_inspection_is_read_only_and_shows_relocated_bytes(self):
        plan = self.fixture / "placement.json"
        inputs = [plan, self.fixture / "fixture.map", self.fixture / "fixture.ihx"]
        inputs += self.paths + [p.with_suffix(".lst") for p in self.paths]
        before = {p: (kp.sha(p), p.stat().st_mtime_ns) for p in inputs}
        args = [sys.executable, str(kp.ROOT / "tools/kernelplace.py"), "inspect", str(plan),
                "--map", str(inputs[1]), "--hex", str(inputs[2])]
        objects = ["--objects", *(str(p) for p in self.paths)]
        for kind, site, fingerprint in (
                ("directive", "view_ops:_CODE:0x1", self.plan["code_data"]["view_ops:_CODE:0x1"]["identity"]),
                ("native", "view_manager:_CODE:0x68", next(g["identity"] for g in self.plan["gates"]
                                                         if g["object"] == "view_manager"))):
            with self.subTest(kind=kind):
                result = subprocess.run([*args, "--site", site, "--identity", kind, *objects],
                                        cwd=sr.ROOT, capture_output=True, text=True, check=True)
                report = json.loads(result.stdout)
                self.assertEqual(report["identity"], fingerprint)
                self.assertEqual(report["site"], site)
                self.assertTrue(report["relocations"])
                self.assertTrue(any(r["object"] != r["linked"] for r in report["bytes"]))
        denied = self.output / "inspect-output.json"
        result = subprocess.run([*args, "--site", "view_ops:_CODE:0x1",
                                 "--output", str(denied), *objects], cwd=sr.ROOT,
                                capture_output=True, text=True)
        self.assertEqual(result.returncode, 1)
        self.assertFalse(denied.exists())
        self.assertEqual(before, {p: (kp.sha(p), p.stat().st_mtime_ns) for p in inputs})

    def test_real_link_and_deterministic_report(self):
        expected = sr.read(self.fixture / "fixture.checked.json")
        first = self.verify()
        self.assertEqual(kp.dump(first), kp.dump(expected))
        self.assertEqual(kp.dump(first), kp.dump(self.verify()))
        self.assertGreaterEqual(sum(row["kind"].startswith("gated-") for row in first["edges"]), 7)
        self.assertEqual(first["providers"]["manager"]["data"]["pages"], [0x86])
        self.assertTrue(first["indirect_open"])

    def test_unconditional_and_conditional_cross_window_branches(self):
        for op in ("call", "call nz,", "jp", "jp z,"):
            with self.subTest(op=op):
                plan, paths, link = self.extra(
                    f".globl _kos_xmem_system_manage\nnegative_probe::\n"
                    f"    {op} _kos_xmem_system_manage\n    ret")
                with self.assertRaisesRegex(kp.PlacementError,
                    r"negative:negative_probe.*\[nucleus\].*_kos_xmem_system_manage.*\[manager\].*use a checked placement gate"):
                    self.verify(plan=plan, paths=paths, link=link)

    def test_raw_call_operand_cannot_bypass_gate(self):
        target = self.verify()["providers"]["manager"]["code"]["address"] & 65535
        plan, paths, link = self.extra(f"negative_probe::\n    call #{target}\n    ret")
        with self.assertRaisesRegex(kp.PlacementError, "direct branch without relocation"):
            self.verify(plan=plan, paths=paths, link=link)

    def test_pointer_is_not_executable_direct_edge(self):
        plan, paths, link = self.extra(".globl _kos_xmem_system_manage\n"
                                      "negative_probe::\n    .db 0xCD\n"
                                      "    .dw _kos_xmem_system_manage",
                                      area="_RCONST")
        report = self.verify(plan=plan, paths=paths, link=link)
        row = next(row for row in report["edges"] if "negative:negative_probe" in row["edge"])
        self.assertEqual(row["kind"], "code-pointer")

    def test_missing_listing_cannot_hide_call_or_writer(self):
        for body, needle in (
                (".globl _kos_xmem_system_manage\ncall _kos_xmem_system_manage\nret",
                 "call _kos_xmem_system_manage"),
                ("ld bc,#1\nout (c),a\nret", "out (c),a")):
            with self.subTest(needle=needle):
                plan, paths, link = self.extra(body)
                listing = paths[-1].with_suffix(".lst")
                rows = listing.read_text().splitlines(keepends=True)
                self.assertEqual(sum(needle in row for row in rows), 1)
                listing.write_text("".join(row for row in rows if needle not in row))
                with self.assertRaisesRegex(kp.PlacementError, "unclassified emitted bytes"):
                    self.verify(plan=plan, paths=paths, link=link)

    def test_linker_anchor_requires_executable_ownership(self):
        start = self.verify()["providers"]["manager"]["code"]["address"]
        base = self.plan["sections"]["_MANAGER"]["base"]
        plan, paths, link = self.extra(f".globl s__MANAGER\ncall s__MANAGER+{start-base}\nret")
        with self.assertRaisesRegex(kp.PlacementError, "lacks executable target ownership"):
            self.verify(plan=plan, paths=paths, link=link)

    def test_listing_instruction_in_data_is_refused(self):
        plan, paths, link = self.extra(".globl _kos_xmem_system_manage\ncall _kos_xmem_system_manage\nret",
                                       area="_COMMON_DATA")
        with self.assertRaisesRegex(kp.PlacementError, "instruction in non-executable area"):
            self.verify(plan=plan, paths=paths, link=link)

    def test_reassembled_writer_cannot_replace_nucleus(self):
        folder = Path(tempfile.mkdtemp(dir=self.output))
        source = folder / "view_static.asm"
        original = (sr.ROOT / "kernel/memory/view_static.asm").read_text()
        updated = original.replace("ld\tbc,#3", "ld\tbc,#1", 1)
        self.assertNotEqual(updated, original)
        source.write_text(updated)
        obj = source.with_suffix(".rel")
        subprocess.run(["sdasz80", "-plosgff", "-Iplatform/zephyr80/public",
                        "-Iplatform/zephyr80/private", "-Ikernel/memory", "-o", str(obj),
                        str(source)], cwd=sr.ROOT, check=True, capture_output=True)
        paths = [obj if old.stem == obj.stem else old for old in self.paths]
        link = folder / "writer"
        kp.link(self.plan, paths, link.with_suffix(".ihx"), "sdldz80")
        with self.assertRaisesRegex(kp.PlacementError, "stale writer contract"):
            self.verify(paths=paths, link=link)

    def test_same_window_wrong_provider_target(self):
        plan = deepcopy(self.plan)
        plan["providers"]["manager"]["code"] = "_kos_xmem_alloc"
        with self.assertRaisesRegex(kp.PlacementError, "bind the exact CODE/DATA provider"):
            self.verify(plan=plan)

    def test_duplicate_and_unresolved_symbol(self):
        for body, error in (("c2_fixed::\nret", "ambiguous symbol c2_fixed"),
                            (".globl missing_external\ncall missing_external", "unresolved target missing_external")):
            with self.subTest(error=error):
                plan, paths, link = self.extra(body, mode="objects")
                with self.assertRaisesRegex(kp.PlacementError, error):
                    kp._link_resolved(plan, paths, link.with_suffix(".ihx"), "sdldz80")

    def test_missing_and_duplicate_object(self):
        for paths in (self.paths[:-1], self.paths + self.paths[:1]):
            with self.subTest(count=len(paths)), self.assertRaisesRegex(kp.PlacementError, "missing, duplicate"):
                self.verify(paths=paths)

    def test_omitted_section(self):
        plan = deepcopy(self.plan)
        plan["objects"]["xmem"]["sections"].remove("_METADATA")
        with self.assertRaisesRegex(kp.PlacementError, "nonempty area _METADATA"):
            self.verify(plan=plan)

    def test_wrong_data_dependency(self):
        plan = deepcopy(self.plan)
        plan["objects"]["xmem"]["data"] = ["boot"]
        with self.assertRaisesRegex(kp.PlacementError, "lacks DATA|DATA backing"):
            self.verify(plan=plan)

    def test_wrong_physical_backing(self):
        plan = deepcopy(self.plan)
        plan["contexts"]["manager"]["pages"][3] = 0xA0
        with self.assertRaisesRegex(kp.PlacementError, "required bank, CODE or DATA backing"):
            self.verify(plan=plan)

    def test_nucleus_fetch_from_working_bank(self):
        plan = deepcopy(self.plan)
        plan["roots"].append({"symbol": "c2_fixed", "context": "working"})
        with self.assertRaisesRegex(kp.PlacementError, "selected bank cannot fetch nucleus"):
            self.verify(plan=plan)

    def test_wrong_window_with_real_linker_output(self):
        plan = deepcopy(self.plan)
        plan["sections"]["_C1_PEER"]["base"] += 0x2000
        link = self.output / "outside"
        kp._link_resolved(plan, self.paths, link.with_suffix(".ihx"), "sdldz80")
        with self.assertRaisesRegex(kp.PlacementError, "outside peer window|outside target window"):
            self.verify(plan=self.plan, link=link)

    def test_altered_dat_writer_operand_fails_linked_check(self):
        plan = deepcopy(self.plan)
        site = "view_static:_CODE:0x6c"
        plan["writers"][site]["port"] = 1
        with self.assertRaisesRegex(kp.PlacementError, "linked DAT port operand differs"):
            self.verify(plan=plan)

    def test_unbound_provider_symbol_fails(self):
        plan = deepcopy(self.plan)
        plan["providers"]["manager"]["code"] = "absent_code"
        with self.assertRaisesRegex(kp.PlacementError, "unresolved provider absent_code"):
            self.verify(plan=plan)


if __name__ == "__main__":
    unittest.main()
