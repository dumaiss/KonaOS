"""Execute assembled production DAT macros with strict full-port decoding.

These fixtures use the actual simulator CPU, not a peer instruction model.
Assembler listings and CPU timing jointly pin the suffix-writer stride.
"""
import re
from pathlib import Path
import sys
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/"tests"))
from tests.cpu_fixture import flat_machine, flat_memory


class TestMapperWriters(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        base = Path(cls.tmp.name)
        source = '\n'.join([
            '.module mapper_writers', '.include "hardware.inc"',
            '.include "memory.inc"', '.include "map_ops.inc"',
            *[name+' = 0xF000' for name in re.findall(r'\.globl\s+(\w+)', (ROOT/'kernel/memory/map_ops.inc').read_text())],
            '.area _FIXTURE (ABS)', '.org 0x100',
            *[f'raw_{n}::\n KOS_DAT_SET {n}\nraw_{n}_end::' for n in range(16)],
            'next_entry::\n KOS_DAT_SET_NEXT\nnext_entry_end::',
            'at_entry::\n KOS_DAT_SET_AT\nat_entry_end::',
            'preserve::\n push bc\n KOS_DAT_SET 15\n pop bc\npreserve_end::',
        ])
        (base/'writer.asm').write_text(source)
        subprocess.run(['sdasz80','-plosgff','-I'+str(ROOT/'platform/zephyr80/public'),
                        '-I'+str(ROOT/'platform/zephyr80/private'),
                        '-I'+str(ROOT/'kernel/memory'), '-o',str(base/'writer.rel'),
                        str(base/'writer.asm')],check=True)
        subprocess.run(['sdldz80','-m','-w','-i',str(base/'writer.ihx'),str(base/'writer.rel')],
                       check=True)
        subprocess.run(['makebin','-s','65536',str(base/'writer.ihx'),str(base/'writer.bin')],
                       check=True)
        from tests.z80sim import read_symbols
        cls.syms = read_symbols(str(base/'writer.map'))
        cls.image = (base/'writer.bin').read_bytes()

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def code(self, name):
        return self.image[self.syms[name]:self.syms[name+'_end']]

    def machine(self, name, n=0):
        z = flat_machine()
        # Keep the executing page outside the entry that this case replaces.
        pc = 0x2000 if n == 7 else 0xE000
        code = self.code(name)
        flat_memory(z)[pc:pc+len(code)] = code
        z.pc, z.sp, z.a, z.f = pc, 0xD000, 0xFF, 0xA5
        z.bc, z.de, z.hl = 0xBEEF, 0xA100, 0xA200
        return z, pc+len(code)

    def finish(self,z,end):
        start=z.tstates
        for _ in range(20):
            if z.pc==end:return z.tstates-start
            z.step()
        self.fail('macro failed to reach its exact end')

    def test_raw_all_slots_and_all_page_bytes(self):
        # Include forced same-value writes and entry15 FFh: full-byte A is data.
        for n in range(16):
            self.assertEqual(len(self.code('raw_'+str(n))),8)
            for page in range(256):
                with self.subTest(slot=n,page=page):
                    z,end=self.machine('raw_'+str(n),n)
                    z.a=page
                    mirror=z.mapper.physical(0xEF10+n)
                    before=(z.f,z.hl,z.de,z.sp,z.iff1,z.iff2)
                    self.assertEqual(self.finish(z,end),35)
                    self.assertEqual(z.mapper.entries[n],page)
                    self.assertEqual(z.phys[mirror],page)
                    self.assertEqual(z.bc,n)
                    self.assertEqual((z.f,z.hl,z.de,z.sp,z.iff1,z.iff2),before)
                    self.assertEqual(z.mapper.dat_bank,0)
                    self.assertEqual(z.mapper.map_enable,1)

    def test_next_all_valid_slots_preserves_stride_and_timing(self):
        self.assertEqual(len(self.code('next_entry')),8)
        self.assertEqual(self.code('next_entry'),bytes([0x1A,0x77,0x41,0xED,0x79,0x13,0x2C,0x0C]))
        for n in range(16):
            z,end=self.machine('next_entry',n)
            z.bc=0xF000|n;z.hl=0xEF10+n
            z.wr(z.de,0xFF)
            self.assertEqual(self.finish(z,end),44)
            self.assertEqual(z.mapper.entries[n],0xFF)
            self.assertEqual(z.bc,(n<<8)|(n+1))
            self.assertEqual(z.hl,0xEF11+n)
            self.assertEqual(z.de,0xA101)
            self.assertEqual(z.f&1,1)  # INC L/C keep incoming carry.

    def test_at_retains_zero_high_port(self):
        self.assertEqual(len(self.code('at_entry')),9)
        for n in range(8):
            z,end=self.machine('at_entry',n);z.c=n
            self.assertEqual(self.finish(z,end),47)
            self.assertEqual(z.mapper.entries[n],0xFF)
            self.assertEqual(z.bc,n)
            self.assertEqual(z.hl,0xEF10+n)

    def test_explicit_preservation_on_stable_stack(self):
        z,end=self.machine('preserve',15)
        self.assertEqual(len(self.code('preserve')),10)
        self.assertEqual(self.finish(z,end),56)
        self.assertEqual(z.bc,0xBEEF)
        self.assertEqual(z.sp,0xD000)
        self.assertEqual(z.mapper.entries[15],0xFF)


class TestProductionWriters(unittest.TestCase):
    """Run linked production routines with real boot placement, before main."""
    @classmethod
    def setUpClass(cls):
        from tests.z80sim import Z80, StopSet, read_symbols
        cls.rom=(ROOT/'build/konaos.bin').read_bytes()
        cls.syms=read_symbols(str(ROOT/'build/konaos.map'))
        z=Z80(cls.rom,b'')
        reason,_=z.run(4000000,stops=StopSet([cls.syms['_kernel_main']]),check_first=True)
        if reason!='stop':raise AssertionError('production stackless boot did not reach kernel_main')
        cls.ram=bytes(z.phys[0x100000:])
        cls.entries=list(z.mapper.entries)
        cls.initial_sp=z.sp

    def machine(self):
        from tests.z80sim import Z80
        z=Z80(self.rom,b'')
        z.phys[0x100000:]=self.ram
        z.mapper.entries[:]=self.entries
        z.mapper.map_enable=1;z.mapper.dat_bank=0
        z.sp=0xF500;z.iff1=z.iff2=False
        return z

    def invoke(self,z,name,limit=2000):
        # Synthetic caller in permanently mapped common RAM; RET is observed,
        # so its address need not contain a fake routine.
        stop=0xF4F0
        z.sp-=2;z.wr16(z.sp,stop);z.pc=self.syms[name]
        writes=[];low=z.sp
        for _ in range(limit):
            if z.pc==stop:return writes,low
            if z.rd(z.pc)==0xED and z.rd(z.pc+1)==0x79 and z.c<16 and not z.b&0x80:
                writes.append((z.c,z.a))
            z.step();low=min(low,z.sp)
        self.fail(name+' failed to return')

    def test_boot_is_stackless_until_first_sp_initialization(self):
        from tests.z80sim import Z80
        for seed in (1, 7, 255):
            with self.subTest(seed=seed):
                z=Z80(self.rom,b'',mapper_seed=seed)
                phases=set();writes=[]
                for _ in range(300000):
                    op=z.rd(z.pc)
                    if op==0x31:  # first LD SP,nn, in copied common startup
                        break
                    self.assertNotIn(op,(0xC5,0xD5,0xE5,0xF5,0xC1,0xD1,0xE1,0xF1,0xCD))
                    if op==0xED and z.rd(z.pc+1)==0x79 and z.c<16 and not z.b&0x80:
                        writes.append((z.c,z.a));phases.add(z.mapper.map_enable)
                    z.step()
                else:self.fail('boot did not initialize SP')
                self.assertEqual(phases,{0,1})
                self.assertEqual([n for n,_ in writes[:16]],list(range(16)))
                self.assertEqual([n for n,_ in writes[-16:]],list(range(16)))
                self.assertEqual(z.pc >> 13,7)
                self.assertEqual(z.mapper.entries[7],0xFF)

    def test_production_boot_maps_mirrors_before_main(self):
        self.assertEqual(self.entries[:8],[0x80,0x81,0x82,0x83,0x84,0,0,0xFF])
        at=0x1FEF10
        self.assertEqual(list(self.ram[at-0x100000:at-0x100000+16]),self.entries)
        self.assertEqual(len(self.rom),524288)

    def test_force_and_restore_every_system_span_same_values(self):
        # All36 legal suffix/range combinations, including count8. Same values
        # keep code/stack visible while proving forced writes are never elided.
        for count in range(1,9):
            for first in range(9-count):
                for name in ('_kos_dat_span_force','_kos_dat_span_restore'):
                    with self.subTest(first=first,count=count,routine=name):
                        z=self.machine();pages=self.entries[first:first+count]
                        wanted,save=0xF300,0xF320
                        for i,p in enumerate(pages):z.wr(wanted+i,p)
                        if name.endswith('restore'):
                            for i,p in enumerate([first,count,*pages]):z.wr(save+i,p)
                            z.hl=save
                        else:
                            z.hl=wanted;z.de=(count<<8)|first
                            z.sp-=2;z.wr16(z.sp,save)
                        writes,_=self.invoke(z,name)
                        self.assertEqual(writes,list(zip(range(first,first+count),pages)))
                        self.assertEqual(list(z.mapper.entries),self.entries)
                        self.assertEqual(z.sp,0xF500)
                        self.assertEqual(bytes(z.rd(0xEF10+i) for i in range(16)),bytes(self.entries))

    def test_raw_copy_retains_source_and_uses_existing_stack(self):
        z=self.machine()
        # Distinct eligible SRAM pages; explicit physical flags.
        src,dst=0x87,0xFE
        payload=bytes(range(32))
        z.phys[src*8192:src*8192+32]=payload
        request=bytes([0,src,dst,0,0,0,0,32,0])
        for i,p in enumerate(request):z.wr(0xF300+i,p)
        z.hl=0xF300
        _,low=self.invoke(z,'_kos_page_copy')
        self.assertEqual(bytes(z.phys[dst*8192:dst*8192+32]),payload)
        self.assertEqual(z.mapper.entries[5:7],[src,dst])
        self.assertEqual(z.sp,0xF500)
        self.assertEqual(low,0xF4FA)  # return + saved source + length; no new push.

    def test_irq_domain_preserves_callback_context_and_restores_pages(self):
        z=self.machine()
        domain=[0x80,0x81,0x82,0xA0,0xA1,0xA2,0xA3,0xFF]
        at=self.syms['_kos_driver_domain']
        for i,p in enumerate(domain):z.wr(at+i,p)
        z.wr16(self.syms['_irq_handler_entry'],0x6000)
        z.wr16(self.syms['_irq_handler_context'],0xBEEF)
        # Real handler code, receiving context in HL in the remapped domain.
        z.phys[0xA0*8192:0xA0*8192+4]=bytes([0x22,0x40,0xF3,0xC9])
        z.hl=0
        writes,low=self.invoke(z,'_ipc_irq_trampoline')
        self.assertEqual(z.rd16(0xF340),0xBEEF)
        self.assertEqual([p for _,p in writes[:4]],domain[3:7])
        self.assertEqual([p for _,p in writes[4:]],self.entries[3:7])
        self.assertEqual(list(z.mapper.entries),self.entries)
        self.assertEqual(z.rd(self.syms['_ipc_irq_active']),0)
        self.assertEqual(z.sp,0xF500)
        self.assertEqual(low,0xF4F6)  # return + saved pages + call + target word.

    def test_cold_pair_preserves_second_page_and_caller_arguments(self):
        z=self.machine()
        # Cold veneer return points at target word and two page operands.
        for i,p in enumerate([0,0x60,0xA0,0xA1]):z.wr(0xF300+i,p)
        # Capture HL/A before returning a distinct result.
        stub=bytes([0x22,0x40,0xF3,0x32,0x42,0xF3,0x21,0x34,0x12,0x3E,0x56,0xC9])
        z.phys[0xA0*8192:0xA0*8192+len(stub)]=stub
        z.wr16(0xF4FE,0xF4F0);z.wr16(0xF4FC,0xF300)
        z.sp=0xF4FC;z.pc=self.syms['kos_cold_call'];z.a=0xD5;z.hl=0xBEEF
        seen=[]
        for _ in range(1000):
            if z.pc==0xF4F0:break
            if z.pc==0x6000:seen.append(tuple(z.mapper.entries[3:5]))
            z.step()
        else:self.fail('cold call did not return')
        self.assertEqual(seen,[(0xA0,0xA1)])
        self.assertEqual((z.rd16(0xF340),z.rd(0xF342)),(0xBEEF,0xD5))
        self.assertEqual((z.hl,z.a),(0x1234,0x56))
        self.assertEqual(list(z.mapper.entries),self.entries)
        self.assertEqual(z.sp,0xF500)
