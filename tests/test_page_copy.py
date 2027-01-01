"""Actual production copy assembly in an isolated SRAM mapping.

Only placement changes: code90/91, data94, stack/state97, direct source92/destination98.
Neither physical80 nor FF contains fixture code, stack, nucleus or common.
"""
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

from tests.z80sim import Z80, read_symbols

ROOT = Path(__file__).resolve().parents[1]
PAGE = 8192


class TestPrivateCopy(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        base = Path(cls.tmp.name)
        source = (ROOT/'kernel/memory/page_copy.asm').read_text()
        source += '\n.globl pages_req, page_kind, pages_move, pages_side\n'
        # The production macros reference platform-owned fixed cache state.
        names = re.findall(r'\.globl\s+(\w+)', (ROOT/'kernel/memory/map_ops.inc').read_text())
        source += '\n'.join(n+' = 0xF100' for n in names) + '\n'
        (base/'copy.asm').write_text(source)
        subprocess.run(['sdasz80', '-plosgff', '-I'+str(ROOT),
                        '-I'+str(ROOT/'platform/zephyr80/public'),
                        '-I'+str(ROOT/'platform/zephyr80/private'),
                        '-I'+str(ROOT/'kernel/memory'), '-o', str(base/'copy.rel'),
                        str(base/'copy.asm')], check=True)
        subprocess.run(['sdldz80', '-m', '-w', '-i', '-b', '_CODE=0x2000',
                        '-b', '_DATA=0x8000', str(base/'copy.ihx'),
                        str(base/'copy.rel')], check=True)
        subprocess.run(['makebin', '-s', '65536', str(base/'copy.ihx'),
                        str(base/'copy.bin')], check=True)
        cls.image = (base/'copy.bin').read_bytes()
        cls.syms = read_symbols(str(base/'copy.map'))

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def machine(self):
        z = Z80(b'', b'')
        # Keep both windows separate from code/data/direct/common placement.
        entries = [0x98, 0x90, 0x91, 0x92, 0x94, 0x95, 0x96, 0x97]
        z.mapper.entries[:] = entries * 2
        z.mapper.map_enable = 1
        z.mapper.dat_bank = 0
        for addr, value in enumerate(self.image):
            z.wr(addr, value)
        for i, value in enumerate(entries * 2):
            z.wr(0xEF10+i, value)
        for address in (0x8F00, 0xEF80, 0xF400):
            for i in range(32): z.wr(address+i, 0xA5)
        z.sp = 0xF000
        z.iff1 = z.iff2 = False
        # Explicit physical disjointness, including request/scratch/mirrors.
        protected = {z.mapper.entries[i] for i in (0, 1, 2, 3, 4, 7)}
        self.assertTrue(protected.isdisjoint({0x80, 0xFF}))
        self.assertEqual(self.syms['kos_driver_copy_stack_top'] -
                         self.syms['kos_driver_copy_stack'], 18)
        return z

    def bytes_at(self, z, addr, data):
        for i, v in enumerate(data): z.wr(addr+i, v)

    def request(self, flags, srcpage, dstpage, src, dst, n):
        return bytes([flags, srcpage, dstpage, src&255, src>>8,
                      dst&255, dst>>8, n&255, n>>8])

    def invoke(self, z, name, args=(), observer=None, limit=200000):
        for value in reversed(args):
            z.sp -= 2; z.wr16(z.sp, value)
        z.sp -= 2; z.wr16(z.sp, 0xF200)
        z.pc = self.syms[name]
        low = z.sp
        before = (z.iff1, z.iff2)
        for _ in range(limit):
            if z.pc == 0xF200:
                self.assertEqual(z.sp, 0xF000)
                self.assertEqual(len(z.phys), 2*1024*1024)
                for address in (0x8F00, 0xEF80, 0xF400):
                    self.assertEqual(bytes(z.rd(address+i) for i in range(32)), bytes([0xA5])*32)
                self.assertEqual((z.iff1, z.iff2), before)
                return low
            if observer: observer(z)
            z.step(); low = min(low, z.sp)
        self.fail('copy failed to return')

    def test_raw_six_kinds_boundary_pages_lengths_and_ignored_operands(self):
        for flags in (0, 1, 2, 4, 5, 6):
            for srcpage, dstpage in ((0x80, 0xFF), (0xFF, 0x80)):
                for n in (1, 17, 8192):
                    with self.subTest(flags=flags, src=srcpage, dst=dstpage, n=n):
                        z = self.machine()
                        z.iff1 = z.iff2 = bool(n&1)
                        src = 0x6000 if flags&1 else 0
                        dst = 0 if not flags&4 else 0x0000
                        # Direct target entry0 is safe fixture RAM98, not code.
                        data = bytes((i*7+13)&255 for i in range(n))
                        source = z.mapper.physical(src) if flags&1 else srcpage*PAGE
                        target = z.mapper.physical(dst) if flags&4 else dstpage*PAGE
                        z.phys[source:source+n] = data
                        z.phys[target:target+PAGE] = bytes([0xA5])*PAGE
                        fixed = bytes(z.phys[0x90*PAGE:0x92*PAGE])
                        self.bytes_at(z, 0xF300, self.request(flags, srcpage, dstpage,
                                                           src, dst, n))
                        z.hl = 0xF300
                        self.assertEqual(self.invoke(z, '_kos_page_copy'), 0xEFFA)
                        want = bytes(n) if flags&2 else data
                        self.assertEqual(bytes(z.phys[target:target+n]), want)
                        self.assertEqual(bytes(z.phys[target+n:target+PAGE]),
                                         bytes([0xA5])*(PAGE-n))
                        self.assertEqual(bytes(z.phys[0x90*PAGE:0x92*PAGE]), fixed)
                        self.assertEqual(z.rd(self.syms['page_kind']), flags)

    def test_alternating_wrapper_chunks_and_deterministic_operands(self):
        z = self.machine()
        srcmap, dstmap = 0xF300, 0xF310
        self.bytes_at(z, srcmap, bytes([0x80, 0xAE, 0xFF]))
        self.bytes_at(z, dstmap, bytes([0xFF, 0xB7, 0x80]))
        for page in (0x80, 0xAE, 0xFF):
            z.phys[page*PAGE:(page+1)*PAGE] = bytes((page+i)&255 for i in range(PAGE))
        for zero, smap, dmap in ((True,0,dstmap), (False,srcmap,dstmap),
                                 (False,0,dstmap), (False,srcmap,0),
                                 (False,0,0), (True,0,0), (False,srcmap,dstmap)):
            src, dst, n = (0x6100 if not smap else 8185), (0x100 if not dmap else 8189), 33
            expected = bytes(n) if zero else bytes(z.rd(src+i) for i in range(n)) if not smap else bytes(z.phys[z.rd(smap+((src+i)//PAGE))*PAGE+(src+i)%PAGE] for i in range(n))
            requests = []
            def watch(cpu):
                if cpu.pc == self.syms['_kos_page_copy']:
                    requests.append(bytes(cpu.rd(cpu.hl+i) for i in range(9)))
            z.hl, z.de = (dmap,dst) if zero else (smap,src)
            args = (n,) if zero else (dmap,dst,n)
            self.invoke(z, '_kos_pages_zero' if zero else '_kos_pages_copy', args, watch)
            actual = bytes(z.rd(dst+i) for i in range(n)) if not dmap else bytes(z.phys[z.rd(dmap+((dst+i)//PAGE))*PAGE+(dst+i)%PAGE] for i in range(n))
            self.assertEqual(actual, expected)
            self.assertTrue(requests)
            offset = 0
            for req in requests:
                flags = (2 if zero else 1 if not smap else 0) | (4 if not dmap else 0)
                a, b = src+offset, dst+offset
                size = min(n-offset, PAGE-b%PAGE if dmap else 65535,
                           PAGE-a%PAGE if smap and not zero else 65535)
                want = self.request(flags, 0 if zero or not smap else z.rd(smap+a//PAGE),
                                    0 if not dmap else z.rd(dstmap+b//PAGE),
                                    0 if zero else a if not smap else a%PAGE,
                                    b if not dmap else b%PAGE, size)
                self.assertEqual(req, want)
                offset += size
            self.assertEqual(offset, n)

    def test_wrapper_zero_length_no_raw_request_and_driver_stack(self):
        z = self.machine()
        z.hl = z.de = 0
        hits = []
        self.invoke(z, '_kos_pages_copy', (0,0,0),
                    lambda cpu: hits.append(cpu.pc) if cpu.pc == self.syms['_kos_page_copy'] else None)
        self.assertEqual(hits, [])
        z.hl = z.de = 0
        self.invoke(z, '_kos_pages_zero', (0,),
                    lambda cpu: hits.append(cpu.pc) if cpu.pc == self.syms['_kos_page_copy'] else None)
        self.assertEqual(hits, [])
        # Maximum ordinary driver raw/loop depth: 10 bytes. Interrupt/RT
        # whole-path overlap remains a separate production integration gate.
        self.bytes_at(z, 0xF300, bytes([0x80, 0xFF]))
        self.bytes_at(z, 0xF310, bytes([0xFF, 0x80]))
        z.hl, z.de = 0xF300, 8180
        before = list(z.mapper.entries)
        stack = self.syms['kos_driver_copy_stack']
        z.wr(self.syms['kos_driver_copy_stack_top'], 0xA5)
        minimum = [self.syms['kos_driver_copy_stack_top']]
        def watch(cpu):
            if stack-1 <= cpu.sp <= self.syms['kos_driver_copy_stack_top']:
                minimum[0] = min(minimum[0], cpu.sp)
        self.invoke(z, '_kos_driver_copy', (0xF310,8185,40), watch)
        self.assertEqual(self.syms['kos_driver_copy_stack_top']-minimum[0], 10)
        self.assertEqual(z.rd(self.syms['kos_driver_copy_stack_top']), 0xA5)
        self.assertEqual(list(z.mapper.entries), before)
        self.assertEqual([z.rd(0xEF10+i) for i in range(16)], before)

    def test_raw_zero_length_remains_prohibited_contract(self):
        # A trusted internal request has no validation/error path; do not
        # execute source-zero length0, whose seed/decrement would underflow.
        text = (ROOT/'kernel/memory/pages.h').read_text()
        self.assertIn('length is 1..2000h', text)
        self.assertIn('Source-zero with length=0 is invalid', text)
