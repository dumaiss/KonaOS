"""Run the compiled public API against a real synchronous card child."""
from pathlib import Path
import hashlib
import subprocess
import unittest
from tests.test_providers import Providers, test_shm_app
from z80sim import read_symbols

class TestOutcome(unittest.TestCase):
    def test_all_status_bits(self):
        here=Path(__file__).resolve().parent
        subprocess.run(["make","-B","-j1","outcome"],cwd=here,check=True)
        p=Providers()
        p.audit=test_shm_app.TestShmIntegratedApps()
        p.mode,p.pages="outcome",[]
        p.exe=(here/"build/user/outcome.exe").read_bytes()
        p.symbols=read_symbols(here/"build/user/outcome/outcome.map")
        print("outcome",hashlib.sha256(p.exe).hexdigest())
        z=p.boot(False,{"OUTCOME.EXE":p.exe})
        p.queue.extend(b"/fs/outcome.exe p\r")
        p.reach("entry")
        for value in [0,0x7fff,0x8000,0xffff,0xfffb]:
            # Avoid re-counting an IRQ returning to the unexecuted marker.
            p.reach("kos_exec_gate")
            p.reach("completed")
            self.assertEqual(z.rd16(p.symbols["_status"]),value)
            print("completed %04X"%value)
        p.reach("done")
        print("missing -ENOENT, five malformed inputs, held sentinel, NULL tail FFFB")
        p.r.pump(z)
        p.prompt()
        p.restored(False)
