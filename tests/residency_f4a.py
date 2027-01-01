"""Mapped observation helpers shared by the current native residency stages."""

import importlib
import os
from pathlib import Path
import shlex
import subprocess
import sys
import time

from tests.system_residency import ROOT, require

PAGE = 0x2000
DAT = 0xFF * PAGE + 0x0F10
CACHED = DAT + 17
REGISTERS = ("a", "f", "bc", "de", "hl", "ix", "iy", "alt_a", "alt_f",
             "alt_b", "alt_c", "alt_d", "alt_e", "alt_h", "alt_l", "sp", "iff1", "iff2")
R1_LIMITS = {
    "exec.enter.first": (1200, 1130),
    **{f"exec.enter.nested.{name}": (1250, 1180) for name in ("over_other", "same_top")},
    **{f"exec.leave.to_{name}": (1300, 1230) for name in ("below", "own")},
    **{f"exec.{op}.refused.{name}": (1650, None)
       for op, names in (("enter", ("stale", "handler", "pool_full")),
                         ("leave", ("not_top", "stale", "handler"))) for name in names},
    "veneer.ordinary.cached": (3300, 2400), "veneer.banked.cached": (2850, 2400),
}


def build_environment():
    # These fixtures have fixed settings. Do not inherit Make overrides,
    # compiler search flags, or Python/loader import overrides.
    return {"PATH": os.environ["PATH"], "LC_ALL": "C", "KOS_JOBS": "1",
            "OMP_NUM_THREADS": "1", "OPENBLAS_NUM_THREADS": "1", "MKL_NUM_THREADS": "1",
            "PYTHONDONTWRITEBYTECODE": "1", "PYTHONNOUSERSITE": "1"}


def run(log, command, cwd, timeout=60):
    start = time.monotonic()
    with log.open("a") as stream:
        print(f"$ {cwd}: {shlex.join(command)}", file=stream, flush=True)
        result = subprocess.run(command, cwd=cwd, stdout=stream,
                                stderr=subprocess.STDOUT, timeout=timeout,
                                env=build_environment())
        print(f"exit={result.returncode} elapsed={time.monotonic() - start:.3f}s",
              file=stream)
    require(result.returncode == 0, f"build command failed ({result.returncode}); {log}")


def board_module(out):
    sys.path.insert(0, str(ROOT / "tests"))
    core = importlib.import_module("simcore.core")
    library = str(out / "libz80core.so")
    if core.LIBRARY != library:
        core.LIBRARY = library
        core._lib = None
    require(Path(core.library()._name).resolve() == Path(library).resolve(),
            "mapped simulator loaded a different library")
    return importlib.import_module("z80sim")


def hw(z):
    return list(z.mapper.entries) + [2 * z.mapper.map_enable + z.mapper.dat_bank]


def mirrors(z):
    return list(z.phys[DAT:DAT + 17])


def physical(page, address):
    return page * PAGE | (address & (PAGE - 1))


def dat_output(z):
    if z.c > 15 or z.rd(z.pc) != 0xED:
        return None
    source = {0x51: "d", 0x59: "e", 0x79: "a"}.get(z.rd(z.pc + 1))
    if source is None:
        return None
    index = 16 if z.b & 0x80 and z.c == 15 else z.c
    return index, getattr(z, source)
