"""West of House on the Mk2 production image, with disjoint turn timings.

Build ../WestOfHouse/app against the current Mk2 SDK first. The existing
read-only woh_probe telemetry supplies input boundaries; guarded calls to
its real game_step/render functions supply inclusive VM/render intervals.
Overall includes command echo, OS work and all residual controller work.
WOH_ACCEPTANCE_OUTPUT selects an optional JSON result path.
"""
import hashlib
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
from replay import board_replay, process_here, shell_process  # noqa: E402
from z80sim import SoundPeer, read_symbols  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
APP = Path(os.environ.get("WOH_APP", ROOT.parent / "WestOfHouse/app"))
EXE = APP / "build/target/user/woh.exe"
MAP = APP / "build/target/user/woh/woh.map"
ARCHIVE = APP / "build/WestOfHouse/WOH.KPR"
IMAGE = ROOT / "build-mk2/konaos-mk2.bin"
PAGE = 0x2000
LIMIT = 400_000_000


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


class TestWoH(unittest.TestCase):
    def test_turns_report_vm_render_and_overall(self):
        for path in (IMAGE, EXE, MAP, ARCHIVE):
            if not path.is_file():
                self.skipTest("build Mk2 and WestOfHouse/app first: %s" % path)
        with tempfile.TemporaryDirectory(prefix="woh-acceptance-") as tmp:
            replay = board_replay("mk2", {}, tmp)
            z = replay.make_cpu()
            z.sound_peer = SoundPeer()
            z.hid.fs2_add("WOH.EXE", EXE.read_bytes())
            z.hid.fs2_add("WOH.KPR", ARCHIVE.read_bytes())
            replay.run_to_pattern(z, r"\n/> $")
            shell = shell_process(replay, z)
            syms = read_symbols(str(MAP))
            probe = syms["_woh_probe"]

            def nucleus(name, size=1):
                at = replay.syms[name]
                base = (z.mapper.entries[at >> 13] << 13) | (at & 0x1FFF)
                return bytes(z.phys[base:base + size])

            def mine():
                pid = process_here(replay, z)
                if pid is None or pid == shell:
                    return False
                # Function symbols may also name code in a far segment.
                # These boundaries are in the app's own resident/home map.
                at = replay.syms["_kos_dat_images"] + 8 * pid + (z.pc >> 13)
                physical = 0x7F * PAGE + (at - 0xE000)
                return z.mapper.entries[8 + (z.pc >> 13)] == z.phys[physical]

            def state():
                b = bytes(z.rd(probe + i) for i in range(32))
                self.assertEqual(b[:4], b"WOH0")
                word = lambda n: int.from_bytes(b[n:n + 2], "little")
                return dict(waiting=b[4], epoch=word(5), room=word(7),
                            commands=word(17),
                            output_bytes=int.from_bytes(b[19:23], "little"),
                            output_hash=int.from_bytes(b[23:27], "little"),
                            title=b[31])

            # SDCC callees pop stack arguments: panel/prompt take one
            # stack byte; the other measured calls use registers only.
            functions = {syms["_game_step"]: ("vm", 0)}
            functions.update({syms["_render_" + name]:
                              ("render", int(name in ("panel", "prompt")))
                              for name in ("title", "game_screen", "scene",
                                           "panel", "prompt")})
            key = syms["_key_pending"]
            frames = []
            totals = {"vm": 0, "render": 0}
            calls = {"vm": 0, "render": 0}

            def phase(epoch=None, title=False):
                start = z.tstates
                before = dict(totals)
                before_calls = dict(calls)

                def hook(_step):
                    if not mine():
                        return None
                    if frames and (z.pc, z.sp) == frames[-1][:2]:
                        _, _, kind, began = frames.pop()
                        if not frames:
                            totals[kind] += z.tstates - began
                            calls[kind] += 1
                    # IRQ return to an entry PC is still the same call.
                    if z.pc in functions and not (
                            frames and frames[-1][0] == z.rd16(z.sp) and
                            frames[-1][1] == ((z.sp + 2 +
                                functions[z.pc][1]) & 0xFFFF)):
                        kind, popped = functions[z.pc]
                        frames.append((z.rd16(z.sp),
                                       (z.sp + 2 + popped) & 0xFFFF,
                                       kind, z.tstates))
                    if z.pc == key and not frames:
                        s = state()
                        if (s["title"] if title else
                                s["waiting"] and s["epoch"] >= epoch):
                            return True
                    return set(functions) | {key} | {f[0] for f in frames}

                self.assertIsNotNone(replay.drive(
                    z, LIMIT, set(functions) | {key}, hook),
                    "WoH did not reach an input boundary: " +
                    "".join(z.glyphs)[-200:] + repr((hex(z.pc), hex(z.sp), frames)))
                overall = z.tstates - start
                vm = totals["vm"] - before["vm"]
                render = totals["render"] - before["render"]
                self.assertLessEqual(vm + render, overall)
                return dict(vm=vm, render=render, overall=overall,
                            other=overall - vm - render,
                            vm_calls=calls["vm"] - before_calls["vm"],
                            render_calls=calls["render"] - before_calls["render"],
                            state=state())

            free = sum(b == 0 for b in nucleus("_kos_page_owner", 64))
            z.hid.hid_queue.extend(b"/fs/woh.exe /fs/WOH.KPR\r")
            title = phase(title=True)
            z.hid.hid_queue.extend(b" ")
            startup = phase(epoch=1)
            self.assertEqual(startup["state"]["room"], 180)
            rows = []
            for index, command in enumerate(("look", "inventory", "north"), 1):
                z.hid.hid_queue.extend(command.encode("ascii") + b"\r")
                result = phase(epoch=index + 1)
                self.assertEqual(result["state"]["commands"], index)
                self.assertFalse(z.hid.hid_queue)
                self.assertGreater(result["vm"], 0)
                self.assertGreater(result["render"], 0)
                if index < 3:
                    self.assertEqual(result["state"]["room"], 180)
                else:
                    self.assertNotEqual(result["state"]["room"], 180)
                rows.append(dict(command=command, **result))
            z.hid.hid_queue.extend(b"\x11")  # Ctrl-Q, not a story command.
            since = len(z.glyphs)
            replay.run_to_pattern(z, r"\n/> $", limit=LIMIT, since=since)
            trace = "".join(z.glyphs[since:])
            self.assertIn("woh: finished", trace)
            self.assertNotIn("[exit", trace)
            self.assertEqual(sum(b == 0 for b in nucleus("_kos_page_owner", 64)),
                             free)
            result = dict(board="mk2", image_sha256=digest(IMAGE),
                          exe_sha256=digest(EXE), archive_sha256=digest(ARCHIVE),
                          boundaries="game_step inclusive; render title/game_screen/scene/panel/prompt inclusive; overall input enqueue to next waiting epoch",
                          title=title, startup=startup, turns=rows)
            output = os.environ.get("WOH_ACCEPTANCE_OUTPUT")
            if output:
                Path(output).write_text(json.dumps(result, indent=2) + "\n")
            for row in rows:
                sys.stderr.write("\nWoH %s: VM %d T, render %d T, overall %d T\n" %
                                 (row["command"], row["vm"], row["render"],
                                  row["overall"]))
