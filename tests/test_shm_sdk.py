"""Publication through the standalone SDK: two programs built outside the
tree share one page on the production image (make all sdk)."""
import os
import re
import shutil
import subprocess
import tarfile
import tempfile
import unittest
from pathlib import Path

from tests.test_production_shell import CARD_PROMPT, ProductionShellReplay
from tests.test_sdk_package import _run_make, _sdk_version
import modpack
from z80sim import read_symbols

ROOT = Path(__file__).resolve().parent.parent
PAGE = 0x2000
WRAPPERS = {'_xpublish', '_xopen', '_xwithdraw'}
ROWS, ROW = 32, 26
RST = {0xE7, 0xEF, 0xF7}  # channel call, view operation, syscall


def member(archive, name):
    """The relocatable module `name` from an SDK library."""
    text = subprocess.run(['sdar', 'p', str(archive), name], check=True,
                          capture_output=True, text=True).stdout
    return modpack.parse_rel(text, name)


class TestPublicationSdk(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tarball = ROOT / 'build/sys' / ('kos-sdk-%s.tar.gz' % _sdk_version())
        for path in (tarball, ROOT / 'build/konaos.bin', ROOT / 'build/konaos.map'):
            if not path.is_file():
                raise AssertionError('%s is missing; run make all sdk' % path)
        cls.tmp = Path(tempfile.mkdtemp(prefix='kos-shm-'))
        cls.addClassCleanup(shutil.rmtree, cls.tmp, True)
        with tarfile.open(tarball) as archive:
            archive.extractall(cls.tmp, filter='data')
        cls.sdk, = cls.tmp.iterdir()
        cls.work = cls.sdk / 'shm'
        shutil.copytree(ROOT / 'tests/shm', cls.work)
        output = _run_make(cls.work)
        if str(ROOT) in output:
            raise AssertionError('the client build reached the OS tree:\n' + output)
        cls.user = cls.work / 'build/user'
        cls.syms = {name: read_symbols(cls.user / name / (name + '.map'))
                    for name in ('shmpub', 'shmuse', 'shmnone')}

    def start(self, names):
        r = ProductionShellReplay.open('build', 'konaos.bin', 'konaos.map')
        z = r.make_cpu(True, {name.upper() + '.EXE': (self.user / (name + '.exe')).read_bytes()
                              for name in names})
        r.run_to(z, CARD_PROMPT)
        r.idle(z)
        return r, z

    def ledger(self, r, z):
        """Owner tags, live object rows and the registry's names and links."""
        owner = r.nucleus(r.syms['_kos_page_owner'])
        # The manager's data sits at its linked address in its own page.
        page, = r.linked_object_pages('metadata')
        table = page * PAGE + (r.syms['_xmem_table'] & (PAGE - 1))
        names = page * PAGE + (r.syms['_shm_names'] & (PAGE - 1))
        rows = [bytes(z.phys[table + ROW * i:table + ROW * (i + 1)]) for i in range(ROWS)]
        return (bytes(z.phys[owner:owner + 128]),
                {i: row for i, row in enumerate(rows) if row[0]},
                bytes(z.phys[names:names + 144]))

    def reach(self, r, z, name, symbol):
        """Stop at a client's marker in that client's own page zero."""
        from linked_entry import LinkedProgram
        from replay import process_here

        program = LinkedProgram(self.user / (name + '.exe'))
        at = program.address(symbol)
        self.assertEqual(at, self.syms[name][symbol])

        def here(_):
            if program.here(z, symbol) and process_here(r, z) == (1 if name == 'shmpub' else 2):
                return True
        self.assertIsNotNone(r.drive(z, 20_000_000, watch={at}, hook=here),
                             (name, symbol, r.trace(z)[-200:]))

    def native(self, z, end, page, window):
        """Run to `end`. Foreground code may use no gate, port or mapper
        change. Returns how many instructions it ran."""
        home = list(z.mapper.entries)
        self.assertEqual(home[8 + (window >> 13)], page)
        count = 0
        while z.pc != end:
            if z.nmi_pending or (z.int_pending and z.iff1 and not z.ei_delay):
                back = (z.pc, z.sp)
                z.step()
                while (z.pc, z.sp) != back or z.mapper.dat_bank != 1:
                    z.step()
                self.assertEqual(list(z.mapper.entries[8:]), home[8:])
                continue
            op = z.rd(z.pc)
            self.assertNotIn(op, RST | {0xD3, 0xDB}, hex(z.pc))
            if op == 0xED:
                self.assertNotIn(z.rd(z.pc + 1) & 0xC6, (0x40,), hex(z.pc))  # IN/OUT (C)
            z.step()
            self.assertEqual((z.mapper.dat_bank, list(z.mapper.entries[8:])), (1, home[8:]))
            count += 1
        self.assertEqual(list(z.mapper.entries[8:]), home[8:])
        return count

    def test_two_packaged_clients_share_one_page(self):
        r, z = self.start(('shmpub', 'shmuse'))
        before = self.ledger(r, z)
        self.assertEqual(before[2][:8], b'KOS.TERM')
        self.assertEqual(before[2][18:], bytes(126))
        self.assertEqual(len(before[1]), 2)
        since = len(z.glyphs)
        z.hid.hid_queue.extend(b'/fs/shmpub.exe\r')
        self.reach(r, z, 'shmpub', '_pub_ready')
        page = z.mapper.entries[8 + 2]
        ready = self.ledger(r, z)
        payload = bytes(z.phys[page * PAGE:(page + 1) * PAGE])
        self.assertEqual(payload, bytes((i ^ (i >> 8) ^ 0xA5) & 255 for i in range(PAGE)))
        self.reach(r, z, 'shmpub', '_pub_named')
        named = self.ledger(r, z)
        # Publication takes one more row and no page, and leaves the bytes.
        self.assertEqual(named[0].count(0), ready[0].count(0))
        self.assertEqual(len(named[1]), len(ready[1]) + 1)
        self.assertEqual(named[2][:18], ready[2][:18])
        self.assertEqual(named[2][18:26], b'A_B.1234')
        self.assertEqual(named[2][36:], bytes(108))
        self.assertEqual(bytes(z.phys[page * PAGE:(page + 1) * PAGE]), payload)

        self.reach(r, z, 'shmuse', '_use_native')
        self.assertEqual(z.mapper.entries[8 + 4], page)
        self.assertNotEqual(z.mapper.entries[8 + 2], page)
        self.assertEqual(bytes(z.phys[page * PAGE:(page + 1) * PAGE]), payload)
        self.assertGreater(self.native(z, self.syms['shmuse']['_use_done'], page, 0x8000), PAGE)

        self.reach(r, z, 'shmpub', '_pub_native')
        # The consumer left one acquisition behind. Its exit returned it.
        self.assertEqual(self.ledger(r, z)[1:], named[1:])
        self.native(z, self.syms['shmpub']['_pub_done'], page, 0x4000)
        r.run_to_pattern(z, r'shm: [^\n]*\n', since=since)
        self.assertIn('shm: PASS', r.trace(z, since))
        r.run_to_pattern(z, r'\n/> $', since=since)
        r.idle(z)
        after = self.ledger(r, z)
        self.assertEqual(after[0], before[0])
        self.assertEqual(after[1], before[1])
        self.assertEqual(after[2], before[2])

    def test_the_wrappers_are_one_small_optional_member(self):
        module = member(self.sdk / 'lib/libkos.lib', 'shm.rel')
        areas = {a.name: a.size for a in module.areas if a.size}
        self.assertEqual(set(areas), {'_CODE'})
        self.assertLessEqual(areas['_CODE'], 160)
        defined = {s.name for s in module.symbols if s.kind == 'def'}
        self.assertEqual(defined & WRAPPERS, WRAPPERS)
        for name in ('shmpub', 'shmuse'):
            self.assertLessEqual(WRAPPERS, set(self.syms[name]))
            # 16 scratch bytes, plus the five namespace blocks if linked.
            self.assertEqual(self.syms[name]['l__KOS_SDK_DATA'],
                             45 if name == 'shmpub' else 16)

    def test_a_private_client_links_no_publication_code(self):
        trees = [self.user / 'shmnone/shmnone.map']
        trees += sorted((ROOT / 'build/sys/user').glob('*/*.map'))
        self.assertGreater(len(trees), 1)
        self.assertNotIn('_con_start', self.syms['shmnone'])
        self.assertFalse(WRAPPERS & set(self.syms['shmnone']))
        for path in trees:
            text = path.read_text()
            with self.subTest(path=path.parent.name):
                symbols = set(read_symbols(path))
                if '_con_start' in symbols:
                    self.assertLessEqual(WRAPPERS, symbols)
                    continue
                self.assertFalse(WRAPPERS & symbols)
                self.assertIsNone(re.search(r'\bshm(\.rel)?\b', text))
        self.assertEqual(self.syms['shmnone']['l__KOS_SDK_DATA'], 16)  # kos_scratch
        r, z = self.start(('shmnone',))
        before = self.ledger(r, z)
        since = len(z.glyphs)
        z.hid.hid_queue.extend(b'/fs/shmnone.exe\r')
        r.run_to_pattern(z, r'\n/> $', since=since)
        self.assertIn('[exit 83]', r.trace(z, since))
        r.idle(z)
        after = self.ledger(r, z)
        self.assertEqual((after[0], after[1], after[2]), before)

    def test_client_sources_use_only_the_packaged_headers(self):
        for path in self.work.glob('*.[ch]'):
            for name in re.findall(r'#\s*include\s+"([^"]+)"', path.read_text()):
                self.assertNotIn('abi/', name)
                self.assertNotIn('internal', name)
                if name not in ('zones.h', 'shm.h'):
                    self.assertTrue((self.sdk / 'include' / name).is_file() or
                                    (self.sdk / 'include/abi' / name).is_file(), name)


if __name__ == '__main__':
    unittest.main()
