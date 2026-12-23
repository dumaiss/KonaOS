"""Integrated real-shell and standalone-SDBench shared-memory acceptance.

Builds test-only adapters around unmodified user/shell and UserSoftware/SDBench
against the unpacked standalone SDK (make all sdk), then runs them on the
production image (build/konaos.bin) and serial-console image.
"""
import hashlib
import json
import re
import shutil
import struct
import tarfile
import tempfile
import unittest
from pathlib import Path

from tests.test_console_serial import SerialBase
from tests.test_processes import VIEW_MAX, VIEW_SIZE
from tests.test_production_shell import CARD_PROMPT, ProductionShellReplay
from tests.test_sdk_package import _run_make, _sdk_version
from z80sim import SoundPeer, read_symbols

ROOT = Path(__file__).resolve().parent.parent
PAGE = 0x2000
ROWS, ROW = 32, 26
RST = {0xE7, 0xEF, 0xF7}  # channel call, view operation, syscall
SHELL_FILES = (
    'main.c', 'parse.c', 'path.c', 'lookup.c', 'builtin.c', 'fscmd.c',
    'shell.h',
)
BENCH = bytes((7 * i) & 0xFF for i in range(16384))


def _checksum(data):
    first = second = 0
    for b in data:
        first = (first + b) & 0xFFFF
        second = (second + first) & 0xFFFF
    return first, second


assert _checksum(BENCH) == (0xE000, 0x6000)


class TestShmIntegratedApps(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tarball = ROOT / 'build/sys' / ('kos-sdk-%s.tar.gz' % _sdk_version())
        for path in (tarball, ROOT / 'build/konaos.bin', ROOT / 'build/konaos.map'):
            if not path.is_file():
                raise AssertionError('%s is missing; run make all sdk' % path)
        cls.tmp = Path(tempfile.mkdtemp(prefix='kos-shm-app-'))
        cls.addClassCleanup(shutil.rmtree, cls.tmp, True)
        with tarfile.open(tarball) as archive:
            archive.extractall(cls.tmp, filter='data')
        cls.sdk, = cls.tmp.iterdir()
        cls.work = cls.sdk / 'shm-app'
        shutil.copytree(ROOT / 'tests/shm/app', cls.work)
        for name in SHELL_FILES:
            shutil.copy2(ROOT / 'user/shell' / name, cls.work / name)
        shutil.copy2(ROOT / 'UserSoftware/SDBench/sdbench.c', cls.work / 'sdbench.c')
        output = _run_make(cls.work)
        if str(ROOT) in output:
            raise AssertionError('adapter build reached the OS tree:\n' + output)
        cls.user = cls.work / 'build/user'
        cls.exes = {name: (cls.user / (name + '.exe')).read_bytes()
                    for name in ('shmshell', 'shmsdb')}
        cls.syms = {name: read_symbols(cls.user / name / (name + '.map'))
                    for name in ('shmshell', 'shmsdb')}
        cls.reports = {name: json.loads((cls.user / name / (name + '.report.json')).read_text())
                       for name in ('shmshell', 'shmsdb')}

    def start(self, extra_files=None):
        files = {
            'SHMSHELL.EXE': self.exes['shmshell'],
            'SDBENCH.EXE': self.exes['shmsdb'],
            'BENCH.BIN': BENCH,
        }
        if extra_files:
            files.update(extra_files)
        r = ProductionShellReplay.open('build', 'konaos.bin', 'konaos.map')
        z = r.make_cpu(True, files)
        z.sound_peer = SoundPeer()
        r.run_to(z, CARD_PROMPT)
        r.idle(z)
        return r, z

    def ledger(self, r, z):
        """Return (page_owners, free_count, live_rows, live_views, registry, channels)."""
        owner = r.nucleus(r.syms['_kos_page_owner'])
        free_addr = r.nucleus(r.syms['_kos_page_free'])
        page, = r.linked_object_pages('metadata')
        table = page * PAGE + (r.syms['_xmem_table'] & (PAGE - 1))
        names = page * PAGE + (r.syms['_shm_names'] & (PAGE - 1))
        views_addr = r.nucleus(r.syms['_kos_views'])
        chan_addr = r.nucleus(r.syms['_ipc_chan'])
        owners = bytes(z.phys[owner:owner + 128])
        free_count = z.phys[free_addr]
        self.assertEqual(owners.count(0), free_count)
        rows = {i: bytes(z.phys[table + ROW * i:table + ROW * (i + 1)])
                for i in range(ROWS) if z.phys[table + ROW * i]}
        views = {i: bytes(z.phys[views_addr + VIEW_SIZE * i:views_addr + VIEW_SIZE * (i + 1)])
                 for i in range(VIEW_MAX) if z.phys[views_addr + VIEW_SIZE * i] & 7}
        reg = bytes(z.phys[names:names + 144])
        chans = {i: bytes(z.phys[chan_addr + 4 * i:chan_addr + 4 * (i + 1)])
                 for i in range(24) if z.phys[chan_addr + 4 * i + 1] != 255}
        return owners, free_count, rows, views, reg, chans

    def assert_restored(self, r, z, prior):
        """Drawing reacquisition can renew the tag, slot or both."""
        live = self.ledger(r, z)
        self.assertEqual(live[:5], prior[:5])
        for table in (prior[5], live[5]):
            for slot, row in table.items():
                self.assertEqual(row[0] & 31, slot)
                self.assertGreater(row[0] >> 5, 0)
        drivers = json.loads((ROOT / "build/konaos.checked.json").read_text())["drivers"]
        video, = [ep["number"] for ep in drivers["v9958"]["endpoints"] if ep["class"] == 2]

        def partition(rows):
            """Only KVIDEO_DRAW_OBJECT may move or renew on a new session."""
            stable, drawing = {}, []
            for slot, row in rows.items():
                if row[2:] == bytes((video | 0x80, 2)):
                    drawing.append(row[1:])
                else:
                    stable[slot] = row
            return stable, sorted(drawing)

        self.assertEqual(partition(live[5]), partition(prior[5]))

    def _marker_addr(self, app, symbol):
        at = self.syms[app][symbol]
        exe = self.exes[app]
        start = int.from_bytes(exe[24:28], 'little') + at - 0x100
        return at, exe[start:start + 8]

    def reach(self, r, z, app, symbol, limit=80_000_000):
        at, code = self._marker_addr(app, symbol)

        def here(_):
            if (z.mapper.dat_bank == 1 and
                    bytes(z.rd(at + i) for i in range(8)) == code):
                return True
            return None

        self.assertIsNotNone(r.drive(z, limit, watch={at}, hook=here),
                             (app, symbol, r.trace(z)[-240:]))

    def reach_any(self, r, z, targets, limit=250_000_000):
        """Run until any (app, symbol) in `targets` is reached."""
        watch = {}
        for app, sym in targets:
            at, code = self._marker_addr(app, sym)
            watch.setdefault(at, []).append((app, sym, code))
        hit = []

        def here(_):
            if z.mapper.dat_bank != 1:
                return None
            cand = watch.get(z.pc)
            if not cand:
                return None
            sample = bytes(z.rd(z.pc + i) for i in range(8))
            for app, sym, code in cand:
                if sample == code:
                    hit.append((app, sym))
                    return True
            return None

        self.assertIsNotNone(r.drive(z, limit, watch=set(watch), hook=here),
                             (targets, r.trace(z)[-240:]))
        return hit[0]

    def native_span(self, z, app, end_symbol, page, window):
        """Step foreground code to `end_symbol` asserting zero syscalls,
        zero IPC/view gates, zero port I/O, zero DAT changes, zero block copies."""
        end, end_code = self._marker_addr(app, end_symbol)
        home = list(z.mapper.entries)
        self.assertEqual(home[8 + (window >> 13)], page)
        insns = 0
        start_t = z.tstates
        irq_t = 0
        while not (z.pc == end and z.mapper.dat_bank == 1 and
                   bytes(z.rd(end + i) for i in range(8)) == end_code):
            if z.nmi_pending or (z.int_pending and z.iff1 and not z.ei_delay):
                back = (z.pc, z.sp)
                t0 = z.tstates
                z.step()
                while (z.pc, z.sp) != back or z.mapper.dat_bank != 1:
                    z.step()
                irq_t += z.tstates - t0
                self.assertEqual(list(z.mapper.entries[8:]), home[8:])
                continue
            op = z.rd(z.pc)
            self.assertNotIn(op, RST | {0xD3, 0xDB}, hex(z.pc))
            if op == 0xED:
                ext = z.rd(z.pc + 1)
                self.assertNotIn(ext & 0xC6, (0x40,), hex(z.pc))  # IN/OUT (C)
                self.assertNotIn(ext, (0xA0, 0xA8, 0xB0, 0xB8), hex(z.pc))  # LDI/LDD/LDIR/LDDR
            z.step()
            self.assertEqual((z.mapper.dat_bank, list(z.mapper.entries[8:])), (1, home[8:]))
            insns += 1
        self.assertEqual(list(z.mapper.entries[8:]), home[8:])
        return insns, (z.tstates - start_t) - irq_t, irq_t

    def send_cmd(self, r, z, line, limit=250_000_000):
        since = len(z.glyphs)
        z.hid.hid_queue.extend(line.encode('ascii') + b'\r')
        r.run_to_pattern(z, r'\n/> $', since=since, limit=limit)
        r.idle(z)
        return r.trace(z, since)

    def enter_adapter_shell(self, r, z):
        since = len(z.glyphs)
        z.hid.hid_queue.extend(b'/fs/shmshell.exe\r')
        r.run_to_pattern(z, r'\n/> $', since=since)
        r.idle(z)
        return r.trace(z, since)

    def test_adapters_use_only_packaged_sdk_and_valid_headers(self):
        for path in (ROOT / 'tests/shm/app').glob('*.[ch]'):
            for inc in re.findall(r'#\s*include\s+"([^"]+)"', path.read_text()):
                self.assertNotIn('abi/', inc)
                self.assertNotIn('internal', inc)
        for name, zone, segs, ship_map in (
            ('shmshell', 4, 3, ROOT / 'build/sys/user/shell/shell.map'),
            ('shmsdb', 5, 0, ROOT / 'UserSoftware/SDBench/build/user/sdbench/sdbench.map'),
        ):
            hdr = self.reports[name]['header']
            self.assertEqual(hdr['stack_size'], 512)
            self.assertEqual(hdr['stack_top'], 0xE000)
            self.assertEqual(hdr['segment_count'], segs)
            if ship_map.is_file():
                self.assertEqual(self.syms[name]['l__KOS_SDK_DATA'],
                                 read_symbols(ship_map)['l__KOS_SDK_DATA'])
            self.assertEqual(self.exes[name][32], (1 << 6) | (1 << 3) | zone)

    def test_normal_sequence_native_spans_and_ledger(self):
        r, z = self.start()
        base = self.ledger(r, z)
        self.assertEqual(base[4][:8], b'KOS.TERM')
        self.assertEqual(base[4][18:], bytes(126))
        self.assertEqual(len(base[2]), 2)
        self.enter_adapter_shell(r, z)
        shell_base = self.ledger(r, z)

        # sdstart: full 8,192-byte zero initialization before discovery.
        since = len(z.glyphs)
        z.hid.hid_queue.extend(b'sdstart\r')
        self.reach(r, z, 'shmshell', '_p_header')
        page = z.mapper.entries[8 + 4]
        self.assertEqual(bytes(z.phys[page * PAGE:(page + 1) * PAGE]), bytes(PAGE))
        pre_pub = self.ledger(r, z)
        insns, fg_t, _ = self.native_span(z, 'shmshell', '_p_publish', page, 0x8000)
        self.assertGreater(insns, 0)
        self.assertGreater(fg_t, 0)
        self.reach(r, z, 'shmshell', '_p_live')
        live = self.ledger(r, z)
        # Publication allocates no second payload page and adds one alias row.
        self.assertEqual(live[1], pre_pub[1])
        self.assertEqual(len(live[2]), len(pre_pub[2]) + 1)
        self.assertEqual(live[4][18:26], b'SD.TEST\0')
        r.run_to_pattern(z, r'\n/> $', since=since)
        r.idle(z)

        # 1. Untimed -n run: native spans, independent A000h mapping, post-close delivery.
        since = len(z.glyphs)
        z.hid.hid_queue.extend(b'/fs/sdbench.exe -n /fs/BENCH.BIN\r')
        self.reach(r, z, 'shmshell', '_p_arm')
        shell_std = (z.rd(0x00FE), z.rd(0x00FF))
        self.native_span(z, 'shmshell', '_p_launch', page, 0x8000)
        # Consumer reaches c_lookup strictly AFTER printing Checksum PASS and closing BENCH.BIN.
        self.reach(r, z, 'shmsdb', '_c_lookup', limit=250_000_000)
        self.assertIn('Checksum: E000:6000  PASS', r.trace(z, since))
        child_std = (z.rd(0x00FE), z.rd(0x00FF))
        self.assertTrue(all(h != 0 for h in shell_std))
        self.assertTrue(all(h != 0 for h in child_std))
        self.assertNotEqual(child_std, shell_std)
        child_chans = self.ledger(r, z)[5]
        drivers = json.loads((ROOT / "build/konaos.checked.json").read_text())["drivers"]
        for h, owner, protocol in zip(child_std, ("v9958", "hid"), (2, 4)):
            endpoint, = [ep["number"] for ep in drivers[owner]["endpoints"]
                         if ep["class"] == protocol]
            row = child_chans[h & 31]
            self.assertEqual((row[0], row[1], row[2]),
                             (h, z.phys[r.nucleus(r.syms["_process_running_pid"])], endpoint))
        self.reach(r, z, 'shmsdb', '_c_native')
        self.assertEqual(z.mapper.entries[8 + 5], page)
        self.assertNotEqual(z.mapper.entries[8 + 4], page)
        c_insns, _, _ = self.native_span(z, 'shmsdb', '_c_done', page, 0xA000)
        self.assertGreater(c_insns, 0)
        self.reach(r, z, 'shmsdb', '_c_end')
        self.reach(r, z, 'shmshell', '_p_verify')
        self.assertEqual(z.mapper.entries[8 + 4], page)
        p_insns, _, _ = self.native_span(z, 'shmshell', '_p_checked', page, 0x8000)
        self.assertGreater(p_insns, 0)
        hit = self.reach_any(r, z, (('shmshell', '_p_accept'), ('shmshell', '_p_reject')))
        self.assertEqual(hit, ('shmshell', '_p_accept'))
        r.run_to_pattern(z, r'\n/> $', since=since)
        r.idle(z)
        txt = r.trace(z, since)
        self.assertIn('Timer: disabled', txt)
        self.assertIn('Checksum: E000:6000  PASS', txt)
        self.assert_restored(r, z, live)

        # 2. Built-in continuity: payload and live ledger untouched.
        payload_before = bytes(z.phys[page * PAGE:(page + 1) * PAGE])
        txt = self.send_cmd(r, z, 'echo continuity')
        self.assertIn('continuity\n', txt)
        self.assertEqual(bytes(z.phys[page * PAGE:(page + 1) * PAGE]), payload_before)
        self.assert_restored(r, z, live)

        # 3. Timed run: timer enabled, native spans, saved view intact.
        since = len(z.glyphs)
        z.hid.hid_queue.extend(b'/fs/sdbench.exe /fs/BENCH.BIN\r')
        self.reach(r, z, 'shmshell', '_p_arm')
        self.native_span(z, 'shmshell', '_p_launch', page, 0x8000)
        self.reach(r, z, 'shmsdb', '_c_native', limit=250_000_000)
        self.assertIn('Checksum: E000:6000  PASS', r.trace(z, since))
        self.assertIn('25.6 us/count', r.trace(z, since))
        self.native_span(z, 'shmsdb', '_c_done', page, 0xA000)
        self.reach(r, z, 'shmshell', '_p_verify')
        self.native_span(z, 'shmshell', '_p_checked', page, 0x8000)
        hit = self.reach_any(r, z, (('shmshell', '_p_accept'), ('shmshell', '_p_reject')))
        self.assertEqual(hit, ('shmshell', '_p_accept'))
        r.run_to_pattern(z, r'\n/> $', since=since)
        r.idle(z)
        self.assert_restored(r, z, live)

        # 4. Second built-in, clean teardown and exit to shipping shell.
        self.assertIn('continuity\n', self.send_cmd(r, z, 'echo continuity'))
        self.send_cmd(r, z, 'sdstop')
        self.assert_restored(r, z, shell_base)
        self.send_cmd(r, z, 'exit')
        self.assert_restored(r, z, base)

    def test_recovery_partial_write_leak_and_failed_launch(self):
        r, z = self.start({'BAD.EXE': b'NOT_A_VALID_KONAOS_EXE_HEADER' + bytes(64)})
        base = self.ledger(r, z)
        self.enter_adapter_shell(r, z)
        shell_base = self.ledger(r, z)

        # 1. Absent publication: SDBench reports PASS and exits 0.
        since = len(z.glyphs)
        z.hid.hid_queue.extend(b'/fs/sdbench.exe -n /fs/BENCH.BIN\r')
        self.reach(r, z, 'shmsdb', '_c_absent', limit=250_000_000)
        r.run_to_pattern(z, r'\n/> $', since=since)
        r.idle(z)
        self.assertIn('Checksum: E000:6000  PASS', r.trace(z, since))
        self.assert_restored(r, z, shell_base)

        # 2. Start publication and verify incompatible version is rejected.
        self.send_cmd(r, z, 'sdstart')
        live = self.ledger(r, z)
        page = live[4][35]
        self.send_cmd(r, z, 'sdbad')
        since = len(z.glyphs)
        z.hid.hid_queue.extend(b'/fs/sdbench.exe -n /fs/BENCH.BIN\r')
        hit = self.reach_any(r, z, (('shmshell', '_p_accept'), ('shmshell', '_p_reject')))
        self.assertEqual(hit, ('shmshell', '_p_reject'))
        r.run_to_pattern(z, r'\n/> $', since=since)
        r.idle(z)

        # 3. Reset and establish a valid prior result.
        self.send_cmd(r, z, 'sdreset')
        since = len(z.glyphs)
        z.hid.hid_queue.extend(b'/fs/sdbench.exe -n /fs/BENCH.BIN\r')
        hit = self.reach_any(r, z, (('shmshell', '_p_accept'), ('shmshell', '_p_reject')))
        self.assertEqual(hit, ('shmshell', '_p_accept'))
        r.run_to_pattern(z, r'\n/> $', since=since)
        r.idle(z)

        # 4. Failure after success rejects stale result.
        since = len(z.glyphs)
        z.hid.hid_queue.extend(b'/fs/sdbench.exe -n /fs/MISSING.BIN\r')
        hit = self.reach_any(r, z, (('shmshell', '_p_accept'), ('shmshell', '_p_reject')))
        self.assertEqual(hit, ('shmshell', '_p_reject'))
        r.run_to_pattern(z, r'\n/> $', since=since)
        r.idle(z)
        self.assertIn('stat /fs/MISSING.BIN failed', r.trace(z, since))
        self.assertIn('[exit 2]', r.trace(z, since))

        # 5. Controlled partial result update interrupted before complete=1.
        self.send_cmd(r, z, 'sdpartial')
        since = len(z.glyphs)
        z.hid.hid_queue.extend(b'/fs/sdbench.exe -n /fs/BENCH.BIN\r')
        self.reach(r, z, 'shmsdb', '_c_partial', limit=250_000_000)
        hit = self.reach_any(r, z, (('shmshell', '_p_accept'), ('shmshell', '_p_reject')))
        self.assertEqual(hit, ('shmshell', '_p_reject'))
        r.run_to_pattern(z, r'\n/> $', since=since)
        r.idle(z)
        self.assertIn('[exit 9]', r.trace(z, since))
        # Confirm body fields were written in the shared page while complete remained 0.
        rec = struct.unpack('<BBBBHBBHIHHBB', bytes(z.phys[page * PAGE:page * PAGE + 20]))
        seq, echo, size, first, second, complete = rec[4], rec[7], rec[8], rec[9], rec[10], rec[11]
        self.assertEqual((echo, size, first, second, complete), (seq, 16384, 0xE000, 0x6000, 0))
        self.assert_restored(r, z, live)
        # Fresh sequence after interrupted partial write succeeds.
        self.send_cmd(r, z, 'sdreset')
        since = len(z.glyphs)
        z.hid.hid_queue.extend(b'/fs/sdbench.exe -n /fs/BENCH.BIN\r')
        hit = self.reach_any(r, z, (('shmshell', '_p_accept'), ('shmshell', '_p_reject')))
        self.assertEqual(hit, ('shmshell', '_p_accept'))
        r.run_to_pattern(z, r'\n/> $', since=since)
        r.idle(z)

        # 6. Leaked consumer exit (skips vclose/xfree) + successful next run.
        self.send_cmd(r, z, 'sdleak')
        since = len(z.glyphs)
        z.hid.hid_queue.extend(b'/fs/sdbench.exe -n /fs/BENCH.BIN\r')
        self.reach(r, z, 'shmsdb', '_c_leak', limit=250_000_000)
        hit = self.reach_any(r, z, (('shmshell', '_p_accept'), ('shmshell', '_p_reject')))
        self.assertEqual(hit, ('shmshell', '_p_accept'))
        r.run_to_pattern(z, r'\n/> $', since=since)
        r.idle(z)
        self.assert_restored(r, z, live)
        self.send_cmd(r, z, 'sdreset')
        since = len(z.glyphs)
        z.hid.hid_queue.extend(b'/fs/sdbench.exe -n /fs/BENCH.BIN\r')
        hit = self.reach_any(r, z, (('shmshell', '_p_accept'), ('shmshell', '_p_reject')))
        self.assertEqual(hit, ('shmshell', '_p_accept'))
        r.run_to_pattern(z, r'\n/> $', since=since)
        r.idle(z)

        # 7. Failed-launch rollback on the production link preserves live publication.
        payload_before = bytes(z.phys[page * PAGE:(page + 1) * PAGE])
        txt_missing = self.send_cmd(r, z, '/fs/NOEXIST.EXE')
        self.assertIn('not found', txt_missing)
        self.assert_restored(r, z, live)
        self.assertEqual(bytes(z.phys[page * PAGE:(page + 1) * PAGE]), payload_before)
        txt_bad = self.send_cmd(r, z, '/fs/BAD.EXE')
        self.assertIn('invalid argument', txt_bad)
        self.assert_restored(r, z, live)
        self.assertEqual(bytes(z.phys[page * PAGE:(page + 1) * PAGE]), payload_before)
        # Subsequent launch still succeeds.
        since = len(z.glyphs)
        z.hid.hid_queue.extend(b'/fs/sdbench.exe -n /fs/BENCH.BIN\r')
        hit = self.reach_any(r, z, (('shmshell', '_p_accept'), ('shmshell', '_p_reject')))
        self.assertEqual(hit, ('shmshell', '_p_accept'))
        r.run_to_pattern(z, r'\n/> $', since=since)
        r.idle(z)

        self.send_cmd(r, z, 'sdstop')
        self.assert_restored(r, z, shell_base)
        self.send_cmd(r, z, 'exit')
        self.assert_restored(r, z, base)

    def test_client_safety_injected_teardown_failures(self):
        r, z = self.start()
        base = self.ledger(r, z)
        self.enter_adapter_shell(r, z)
        shell_base = self.ledger(r, z)

        self.send_cmd(r, z, 'sdstart')
        live = self.ledger(r, z)

        # Consumer APP F-02: injected vclose failure, then injected xfree failure.
        for cmd in ('sdinjc', 'sdinjf'):
            with self.subTest(consumer_inject=cmd):
                self.send_cmd(r, z, cmd)
                since = len(z.glyphs)
                z.hid.hid_queue.extend(b'/fs/sdbench.exe -n /fs/BENCH.BIN\r')
                hit = self.reach_any(r, z, (('shmshell', '_p_accept'), ('shmshell', '_p_reject')))
                self.assertEqual(hit, ('shmshell', '_p_accept'))
                r.run_to_pattern(z, r'\n/> $', since=since)
                r.idle(z)
                self.assert_restored(r, z, live)

        # Publisher APP F-02: inject failures at all 3 teardown stages (bitmask 7).
        self.send_cmd(r, z, 'sdinj 7')
        # Attempt 1: xwithdraw fails -> ptr=0, owned=1, mapped=1, pub=1, w=1 c=0 f=0.
        self.send_cmd(r, z, 'sdstop')
        self.assertIn('sd: owned=1 mapped=1 pub=1 ptr=0 w=1 c=0 f=0',
                      self.send_cmd(r, z, 'sdprobe'))
        # Live ownership cannot be overwritten while partial state remains.
        self.send_cmd(r, z, 'sdstart')
        self.assertIn('sd: owned=1 mapped=1 pub=1 ptr=0 w=1 c=0 f=0',
                      self.send_cmd(r, z, 'sdprobe'))

        # Attempt 2: xwithdraw succeeds, vclose fails -> pub=0, mapped=1, owned=1, w=2 c=1 f=0.
        self.send_cmd(r, z, 'sdstop')
        self.assertIn('sd: owned=1 mapped=1 pub=0 ptr=0 w=2 c=1 f=0',
                      self.send_cmd(r, z, 'sdprobe'))
        self.assertEqual(self.ledger(r, z)[4][18:26], bytes(8))  # name withdrawn

        # Attempt 3: xwithdraw NOT repeated (w stays 2), vclose succeeds, xfree fails -> w=2 c=2 f=1.
        self.send_cmd(r, z, 'sdstop')
        self.assertIn('sd: owned=1 mapped=0 pub=0 ptr=0 w=2 c=2 f=1',
                      self.send_cmd(r, z, 'sdprobe'))

        # Attempt 4: xwithdraw/vclose NOT repeated, xfree succeeds -> owned=0, w=2 c=2 f=2.
        self.send_cmd(r, z, 'sdstop')
        self.assertIn('sd: owned=0 mapped=0 pub=0 ptr=0 w=2 c=2 f=2',
                      self.send_cmd(r, z, 'sdprobe'))
        self.assert_restored(r, z, shell_base)
        self.send_cmd(r, z, 'exit')
        self.assert_restored(r, z, base)

    def test_redirection_standard_channels_preserved(self):
        # Part A: production image standard channel handles and IPC rows unchanged.
        r, z = self.start()
        base_chans = self.ledger(r, z)
        self.enter_adapter_shell(r, z)
        shell_chans = self.ledger(r, z)
        self.send_cmd(r, z, 'sdstart')
        self.assertEqual(self.ledger(r, z)[5], shell_chans[5])
        self.send_cmd(r, z, 'sdstop')
        self.assert_restored(r, z, shell_chans)
        self.send_cmd(r, z, 'exit')
        self.assert_restored(r, z, base_chans)

        # Part B: redirected standard console (console-serial image on SIO0/B).
        serial_img = ROOT / 'build-console-serial-selftest/konaos-console-serial-selftest.bin'
        if not serial_img.is_file():
            self.fail('%s is missing; run make console-serial-image' % serial_img)

        class _SerialRunner(SerialBase):
            IMAGE_SUBDIR = 'build-console-serial-selftest'
            IMAGE_NAME = 'konaos-console-serial-selftest.bin'

            def runTest(self):
                pass

        sr = _SerialRunner()
        sr.load_image()
        sz = sr.make_cpu()
        for fname, fdata in (
            ('SHMSHELL.EXE', self.exes['shmshell']),
            ('SDBENCH.EXE', self.exes['shmsdb']),
            ('BENCH.BIN', BENCH),
        ):
            sz.hid.fs2_add(fname, fdata)
        sz.sio_rx.extend(sr.HOST_SYNC)
        sr.start_kernel(sz)
        sr.run_until(sz, [b'/> ', b'PANIC'], limit=60_000_000)

        def serial_cmd(line, limit=250_000_000):
            start = len(sz.sio_tx)
            sz.sio_rx.extend(line.encode('ascii') + b'\r')
            sr.run_until(sz, [b'/> ', b'PANIC'], since=start, limit=limit)
            return bytes(sz.sio_tx[start:]).decode('ascii', 'replace')

        serial_cmd('/fs/shmshell.exe')
        serial_cmd('sdstart')
        out = serial_cmd('/fs/sdbench.exe -n /fs/BENCH.BIN')
        self.assertIn('Checksum: E000:6000  PASS', out)
        serial_cmd('sdstop')
        self.assertIn('sd: owned=0 mapped=0 pub=0 ptr=0', serial_cmd('sdprobe'))
        serial_cmd('exit')


if __name__ == '__main__':
    unittest.main()
