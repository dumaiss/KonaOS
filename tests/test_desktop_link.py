"""KView's transport and the SDK client library as real programs under the shell."""
import unittest

from tests import test_process_jobs as jobs
from z80sim import read_symbols

CPU_HZ = jobs.CPU_HZ
USER = jobs.ROOT / "build/sys/user"


class DesktopLink(jobs.JobReplay):
    desktop = "zdesk"

    def setUp(self):
        super().setUp()
        self.z = self.r.make_cpu(files={
            name + ".EXE": (USER / (program + ".exe")).read_bytes()
            for name, program in (("ZDESK", self.desktop), ("ZLINK", "zlink"), ("SPIN", "spin"))})
        self.until(b"/> ", limit=60_000_000)
        self.symbols = read_symbols(str(USER / f"{self.desktop}/{self.desktop}.map"))
        self.seen = len(self.z.sio_tx)

    def bg(self, job, program, tail=b""):
        self.until(b"[job %d]" % job, b"bg /fs/" + program + b".EXE " + tail + b"\r",
                   limit=80_000_000)
        self.until(b"/> ")

    def output(self):
        return bytes(self.z.sio_tx[self.seen:])

    def exits(self, text, limit=600_000_000):
        start = self.z.tstates
        while text not in self.output():
            self.assertLess(self.z.tstates - start, limit, (text, self.output()[-300:]))
            self.z.run(500_000)
        return (self.z.tstates - start) * 1000 / CPU_HZ

    def settle(self, ms=600):
        self.z.run(ms * CPU_HZ // 1000)

    def desk(self, name, size=2, pid=1):
        """Read a variable of the stand-in desktop through its page table."""
        at = self.symbols["_" + name]
        page = self.z.phys[self.table() + pid * 256 + 21 + (at >> 13)]
        base = (page << 13) + (at & 0x1fff)
        return int.from_bytes(self.z.phys[base:base + size], "little")

    def used(self):
        size = 10
        at = self.symbols["_client"]
        page = self.z.phys[self.table() + 256 + 21 + (at >> 13)]
        base = (page << 13) + (at & 0x1fff)
        return [self.z.phys[base + n * size + 5] for n in range(6)]

    def test_two_clients_and_leaving(self):
        self.bg(1, b"ZDESK", b"stop 2")
        self.settle()
        self.bg(2, b"ZLINK", b"p")
        self.bg(3, b"ZLINK", b"p")
        print("two times 1000 PINGs", self.exits(b"[job 2 exit 0]"), "ms")
        self.exits(b"[job 3 exit 0]")
        self.exits(b"[job 1 exit 0]")

    def test_full_rings(self):
        self.bg(1, b"ZDESK", b"stop 2")
        self.settle()
        self.bg(2, b"ZLINK", b"r")
        self.settle(800)
        self.bg(3, b"ZLINK", b"r")
        self.settle(100)
        self.exits(b"[job 2 exit 0]")
        blocked = self.desk("zdesk_blocked")
        print("replies without room", blocked, "rounds", self.desk("zdesk_rounds"))
        self.exits(b"[job 3 exit 0]")
        self.exits(b"[job 1 exit 0]")
        self.assertGreater(blocked, 10)

    def test_reconnect(self):
        self.bg(1, b"ZDESK", b"stop E")  # 21 = E - 0
        self.settle()
        self.bg(2, b"ZLINK", b"q")
        self.exits(b"[job 2 exit 0]")
        self.exits(b"[job 1 exit 0]")

    def test_six_slots_kill_and_end(self):
        self.bg(1, b"ZDESK")
        self.settle()
        for job in range(2, 8):
            self.bg(job, b"ZLINK", b"i")
            self.settle()
        self.assertEqual(self.used(), [1] * 6)
        self.bg(8, b"ZLINK", b"f")
        self.exits(b"[job 8 exit 0]")
        # Another desktop leaves this one alone.
        self.bg(8, b"ZDESK")
        self.exits(b"[job 8 exit 9]")
        # Idle: nobody gets a turn, and mail alone never scans the rows.
        rounds, scans = self.desk("zdesk_rounds"), self.desk("zdesk_scans")
        self.settle(1000)
        self.assertEqual((self.desk("zdesk_rounds"), self.desk("zdesk_scans")), (rounds, scans))
        self.until(b"[job 4 killed]", b"kill 4\r", limit=60_000_000)
        self.settle()
        self.assertEqual(self.used(), [1, 1, 0, 1, 1, 1])
        self.bg(4, b"ZLINK", b"b")
        self.exits(b"[job 4 exit 61]")
        self.assertEqual(self.used(), [1, 1, 0, 1, 1, 1])
        self.bg(4, b"ZLINK", b"p")
        self.exits(b"[job 4 exit 0]")
        self.until(b"[job 1 killed]", b"kill 1\r", limit=60_000_000)
        for job in (2, 3, 5, 6, 7):
            self.exits(b"[job %d exit 60]" % job, 200_000_000)
        # The name is free again.
        self.seen = len(self.z.sio_tx)
        self.until(b"]\r\n/> ", b"bg /fs/ZDESK.EXE stop 1\r", limit=80_000_000)
        self.settle()
        self.until(b"]\r\n/> ", b"bg /fs/ZLINK.EXE p\r", limit=80_000_000)
        while self.output().count(b" exit 0]") < 2:
            self.assertLess(self.z.tstates, 3_000_000_000, self.output())
            self.z.run(500_000)

    def test_no_desktop(self):
        self.bg(1, b"ZLINK", b"i")
        self.exits(b"[job 1 exit 31]")

    def test_measure(self):
        self.bg(1, b"ZDESK")
        self.settle()
        for busy in (False, True):
            if busy:
                self.bg(2, b"SPIN")
            job = 3 if busy else 2
            self.bg(job, b"ZLINK", b"p")
            t = self.exits(b"[job %d exit 0]" % job, 900_000_000)
            print("1000 PINGs", "beside a busy program" if busy else "alone", t, "ms")


# Only the helpers of the job tests are wanted here.
for _name in dir(jobs.JobReplay):
    if _name.startswith("test_") and _name not in vars(DesktopLink):
        setattr(DesktopLink, _name, None)


class MappedLink(DesktopLink):
    """The transport of KDesk, which maps the shared page."""
    desktop = "zdeskm"


if __name__ == "__main__":
    unittest.main()
