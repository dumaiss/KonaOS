"""Program-qualified observation of SDK calls in primary and overlaid CODE."""
import hashlib
import json
import re
from pathlib import Path

from replay import process_here, shell_process


class LinkedProgram:
    """Pair one packed program with its exact map and loaded code bytes."""

    def __init__(self, path):
        path = Path(path)
        self.image = path.read_bytes()
        base = path.parent / path.stem / path.stem
        report = json.loads(base.with_suffix(".report.json").read_text())
        assert hashlib.sha256(self.image).hexdigest() == report["sha256"]
        self.entries = {}
        segment = None
        for line in base.with_suffix(".map").read_text().splitlines():
            area = re.match(r"^(\S+)\s+[0-9A-Fa-f]+\s+[0-9A-Fa-f]+\s+=", line)
            if area:
                overlay = re.fullmatch(r"_XSEG(\d+)", area[1])
                segment = report["segments"][int(overlay[1])-1] if overlay else None
            item = re.match(r"^\s+([0-9a-fA-F]{8})\s+(\S+)\s+", line)
            if not item:
                continue
            pc = int(item[1], 16)
            offset = ((segment["payload_offset"] + pc - segment["link_base"])
                      if segment else report["header"]["primary_payload_offset"] + pc - 256)
            self.entries[item[2]] = pc, self.image[offset:offset+12]

    def address(self, name):
        return self.entries[name][0]

    def here(self, z, name):
        """Check working bank and bytes under the live DAT mapping."""
        pc, code = self.entries[name]
        return (z.pc == pc and z.mapper.map_enable and z.mapper.dat_bank == 1
                and len(code) == 12 and
                all(z.rd(pc+i) == b for i, b in enumerate(code)))


class ChildCalls:
    """Track calls across interrupts and overlay returns within one child."""

    def __init__(self, replay, z, program):
        self.replay = replay
        self.program = program
        self.shell = shell_process(replay, z)
        self.shell_page = z.mapper.entries[8]
        self.child = None
        self.pending = {}

    def active(self, z):
        if z.mapper.dat_bank != 1 or z.mapper.entries[8] == self.shell_page:
            return False
        pid = process_here(self.replay, z)
        return pid is not None and pid != self.shell and self.child in (None, pid)

    def enter(self, z, name):
        if not self.program.here(z, name) or not self.active(z) or name in self.pending:
            return False
        self.child = process_here(self.replay, z)
        ret = z.rd16(z.sp)
        self.pending[name] = (ret, z.sp+2, z.mapper.physical(ret), z.hl, z.de)
        return True

    def leave(self, z):
        for name, (ret, sp, physical, hl, de) in list(self.pending.items()):
            if (z.pc == ret and z.sp == sp and self.active(z) and
                    z.mapper.physical(ret) == physical):
                del self.pending[name]
                return name, hl, de
        return None


def video_rows(replay, z):
    """Live (owner, object) rows from the exact VIDEO endpoint, tags checked."""
    endpoint, = [ep["number"] for ep in replay.checked_link["drivers"]["v9958"]["endpoints"]
                 if ep["class"] == 2]
    result = []
    for (_, index), (tag, owner, target, obj) in replay.live_channels(z).items():
        if owner == 255 or target & 15 != endpoint:
            continue
        assert tag & 31 == index and tag >> 5
        assert target == (endpoint | (0x80 if obj == 2 else 0))
        result.append((owner, obj))
    return sorted(result)


def assert_shell_video(case, z):
    """A clean prompt has exactly the root route, guard and exclusive draw."""
    # The prompt can be visible while the kernel is between two programs
    # and none is running (255). Let it finish that switch.
    for _ in range(100000):
        pid = shell_process(case, z)
        if pid != 255:
            break
        z.step()
    assert pid == 0
    case.assertEqual(video_rows(case, z), [(pid, 0), (pid, 1), (pid, 2)])
    address = case.driver_physical(z, case.syms["_v9958_state"] + 1, "driver_state")
    case.assertEqual(z.phys[address], 1)
