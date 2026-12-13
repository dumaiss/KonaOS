"""Phrase foreground boundary tests; target execution lives in sndtest phrase modes."""
import ctypes as C
import os
import subprocess
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / 'user/sdk/snd/src'
U = C.c_uint  # The existing host shim uses SDK unsigned-int uint16_t.
B = C.c_ubyte

class Event(C.Structure):
    _fields_ = [('kind', B), ('note', B), ('ticks', U)]

class Instrument(C.Structure):
    _fields_ = [('kind', B), ('peak', B), ('gate', U), ('attack', B),
                ('decay', B), ('sustain', B), ('release', B), ('mode', B), ('rate', B)]

class TestPhraseHost(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        build = ROOT / 'build/host/snd'
        build.mkdir(parents=True, exist_ok=True)
        out = build / 'phrase.so'
        subprocess.run(['cc', '-shared', '-fPIC', '-std=c99', '-Wall', '-Wextra', '-Werror',
                        '-I'+str(ROOT/'tests/snd/host/include'), '-I'+str(ROOT/'abi'),
                        '-I'+str(ROOT/'user/sdk/include'), '-I'+str(SRC),
                        *[str(SRC/(n+'.c')) for n in ['snd_manual','snd_envelope','snd_tables',
                                                      'snd_phrase_parse','snd_phrase_compile','snd_phrase_play']],
                        str(ROOT/'tests/snd/host/host_phrase.c'), '-o', str(out)], check=True, cwd=ROOT)
        cls.lib = C.CDLL(str(out))
        cls.lib.snd_phrase_parse.argtypes = [C.c_char_p,U,C.POINTER(Event),U,C.POINTER(U),C.POINTER(U)]
        cls.lib.snd_phrase_compile.argtypes = [C.POINTER(Event),U,B,C.POINTER(B),U,C.POINTER(U)]
        cls.lib.snd_phrase_start.argtypes = [B,C.POINTER(B),U]

    def setUp(self):
        C.c_int.in_dll(self.lib,'snd_handle').value = 1
        U.in_dll(self.lib,'snd_reserved_voices').value = 0
        for name in ['snd_voice_active','snd_phrase_owned']:
            a = (B*16).in_dll(self.lib,name)
            for i in range(16): a[i] = 0
        noise = (B*4).in_dll(self.lib,'snd_desired_noise')
        for i in range(4): noise[i] = 0xe0
        self.inst = Instrument(0,200,8,2,2,120,2,0,0)
        self.assertEqual(self.lib.snd_define_instrument(0,C.byref(self.inst)),0)

    def parse(self,text,default=8,capacity=16):
        events = (Event*16)()
        C.memset(C.addressof(events),0xa5,C.sizeof(events))
        before = bytes(events)
        count, offset = U(999), U(999)
        result = self.lib.snd_phrase_parse(text,default,events,capacity,C.byref(count),C.byref(offset))
        return result, events, count.value, offset.value, before

    def test_pitch_mapping_durations_and_whitespace(self):
        result, events, count, offset, _ = self.parse(b'a0 cb4 b#3 c4@65535 | ~@1\tbb7')
        self.assertEqual((result,count,offset),(0,6,65535))
        self.assertEqual([(e.kind,e.note,e.ticks) for e in events[:count]],
                         [(0,0,8),(0,38,8),(0,39,8),(0,39,65535),(1,0,1),(0,85,8)])
        self.assertEqual(self.parse(b' \n | |\t')[2],0)

    def test_invalid_tokens_preserve_entire_event_storage(self):
        for bad in [b'c0',b'C4',b'c4|',b'|c4',b'c8',b'c44',b'c#',b'~4',b'c4@',
                    b'c4@0',b'c4@65536',b'c4@-1',b'c4@+1',b'c4@12x',b'c4,d4',b'{c4}']:
            with self.subTest(bad=bad):
                result, events, count, offset, before = self.parse(b'a4 '+bad)
                self.assertEqual((result,count,offset),(-2,0,3))
                self.assertEqual(bytes(events),before)

    def test_capacity_and_long_input_diagnostics(self):
        result, events, count, offset, before = self.parse(b'c4 d4',capacity=1)
        self.assertEqual((result,count,offset),(-2,0,3))
        self.assertEqual(bytes(events),before)
        self.assertEqual(self.parse(b' '*65534)[0],0)
        self.assertEqual(self.parse(b' '*65535)[0],-2)
        self.assertEqual(self.parse(b'a4',default=0)[0],-2)

    def test_null_required_arguments(self):
        out, error = U(),U()
        self.assertEqual(self.lib.snd_phrase_parse(None,1,None,0,C.byref(out),C.byref(error)),-2)
        self.assertEqual(self.lib.snd_phrase_parse(b'',1,None,0,None,C.byref(error)),-2)
        self.assertEqual(self.lib.snd_phrase_parse(b'',1,None,0,C.byref(out),None),-2)
        self.assertEqual(self.lib.snd_phrase_parse(b'',1,None,0,C.byref(out),C.byref(error)),0)
        self.assertEqual(self.lib.snd_phrase_compile(None,0,0,None,0,None),-2)

    def compiled(self,events,instrument=0):
        count = U()
        self.assertEqual(self.lib.snd_phrase_compile(events,len(events),instrument,None,0,C.byref(count)),0)
        out = (B*(count.value+2))(*([0xa5]*(count.value+2)))
        self.assertEqual(self.lib.snd_phrase_compile(events,len(events),instrument,
                         C.cast(C.byref(out,1),C.POINTER(B)),count.value,C.byref(count)),0)
        self.assertEqual((out[0],out[-1]),(0xa5,0xa5))
        return bytes(out[1:-1])

    def test_known_program_exact_sizing_and_manual_envelope(self):
        events = (Event*2)(Event(0,39,8),Event(1,0,3))
        program = self.compiled(events)
        manual = (B*512)(); n=U()
        self.lib.snd_compile_note_program(manual,512,C.byref(n),39,8,C.byref(self.inst))
        self.assertEqual(program,bytes(manual[:n.value-1])+bytes([4,1,2,0,4,3,2,0,0]))
        self.assertEqual(self.compiled((Event*0)()),bytes([2,0,0]))

    def test_capacity_invalid_events_and_overflow_leave_buffer(self):
        output=(B*512)(*([0xa5]*512)); n=U(10)
        for events,capacity,error in [((Event*1)(Event(0,39,8)),1,-6),
                                      ((Event*1)(Event(2,39,8)),512,-2),
                                      ((Event*1)(Event(0,96,8)),512,-2),
                                      ((Event*1)(Event(1,1,8)),512,-2),
                                      ((Event*1)(Event(0,39,0)),512,-2)]:
            self.assertEqual(self.lib.snd_phrase_compile(events,len(events),0,output,capacity,C.byref(n)),error)
            self.assertEqual(n.value,0)
            self.assertEqual(bytes(output),bytes([0xa5]*512))
        events=(Event*16383)(*[Event(1,0,65535)]*16383)
        self.assertEqual(self.lib.snd_phrase_compile(events,len(events),0,None,0,C.byref(n)),-2)

    def test_long_waits_silent_notes_and_validator_agree(self):
        for peak in [0,1,200,255]:
            inst=Instrument(0,peak,1,255,255,peak,255,0,0)
            self.assertEqual(self.lib.snd_define_instrument(0,C.byref(inst)),0)
            events=(Event*3)(Event(0,39,65535),Event(0,40,1),Event(1,0,65535))
            program=self.compiled(events)
            data=(B*len(program)).from_buffer_copy(program)
            self.assertEqual(self.lib.snd_phrase_start(0,data,len(data)),0)
            self.assertEqual(self.lib.snd_phrase_stop(0),0)
            p=waits=0
            while p<len(program):
                op=program[p];p+=1
                if op==0: break
                if op==1:p+=2
                elif op==2:p+=1
                else:
                    delay=program[p];p+=1
                    if op==5:delay+=program[p]*256;p+=1
                    self.assertGreater(delay,0);waits+=delay
            self.assertGreaterEqual(waits,131070)

    def test_zero_sustain_preserves_gate_and_release_silence(self):
        inst=Instrument(0,200,100,0,1,0,10,0,0)
        self.assertEqual(self.lib.snd_define_instrument(0,C.byref(inst)),0)
        program=self.compiled((Event*1)(Event(0,39,100)))
        # Initial peak occupies one tick, zero decay step + gate + release 111.
        self.assertIn(bytes([4,111]),program)

    def test_noise_coupling_both_admission_orders(self):
        program=self.compiled((Event*1)(Event(0,39,8)))
        data=(B*len(program)).from_buffer_copy(program)
        self.assertEqual(self.lib.snd_phrase_start(2,data,len(data)),0)
        self.assertEqual(self.lib.snd_set_noise(3,1,3),-4)
        self.assertEqual(self.lib.snd_phrase_stop(2),0)
        self.assertEqual(self.lib.snd_set_noise(3,1,3),0)
        self.assertEqual(self.lib.snd_phrase_start(2,data,len(data)),-4)

    def test_borrow_ownership_stop_and_adversarial_programs(self):
        program=self.compiled((Event*1)(Event(0,39,8)))
        data=(B*len(program)).from_buffer_copy(program)
        self.assertEqual(self.lib.snd_phrase_start(0,data,len(data)),0)
        self.assertEqual(self.lib.snd_phrase_start(4,data,len(data)),0)
        self.assertEqual(self.lib.snd_note_off(0),-4)
        self.assertEqual(self.lib.snd_note_on(0,39,0),-4)
        self.assertEqual(self.lib.snd_phrase_start(0,data,len(data)),-4)
        self.assertEqual(self.lib.snd_phrase_stop(0),0)
        self.assertEqual(self.lib.snd_phrase_stop(4),0)
        self.assertEqual(self.lib.snd_note_on(0,39,0),0)
        self.assertEqual(self.lib.snd_phrase_stop(0),-4)
        self.lib.snd_voice_clear(0)
        for raw in [b'',bytes([2]),bytes([1,0,4,2,0,0]),bytes([4,0,2,0,0]),
                    bytes([5,0,0,2,0,0]),bytes([3,0xe0,2,0,0]),bytes([2,255,0]),
                    bytes([2,0,0,0]),bytes([2,0]*5+[0])]:
            bad=(B*len(raw)).from_buffer_copy(raw)
            self.assertEqual(self.lib.snd_phrase_start(0,bad,len(raw)),-2)
        self.assertEqual(self.lib.snd_phrase_start(3,data,len(data)),-2)
        U.in_dll(self.lib,'snd_reserved_voices').value=1
        self.assertEqual(self.lib.snd_phrase_start(0,data,len(data)),-4)

from tests.snd_harness import SndReplay, split_ticks, tick_code_ranges
from tests.required import require
from tests.test_snd import SndModel, compile_note, PLUCK

class TestPhraseWaitModel(unittest.TestCase):
    def test_wait_less_equal_greater_than_elapsed(self):
        # Literal engine rule from snd_voice.asm _op_wait/_wait_next_tick:
        # WAIT n with remaining r stores n-r if n>r,1 if n==r, otherwise
        # keeps executing with r-n. No generated trace supplies these answers.
        for elapsed,wait,active,level in [(1,2,1,200),(3,1,1,200),(4,1,1,0)]:
            model=SndModel(exact_wait=True)
            model.programs[0]=[2,200,4,3,2,0,4,1,0]
            model.install(0)
            model.tick(elapsed)
            self.assertEqual((model.wait[0],model.active[0],model.level[0]),
                             (wait,active,level))

@require((ROOT/'build/sys/user/sndtest.exe').exists(), 'run make')
class TestPhraseReplay(SndReplay):
    def test_two_voices_modes_catchup_and_manual_comparator(self):
        inst = dict(PLUCK, attack=2, decay=2, release=2)
        programs = compile_note(39,2,inst)[:-1]+[4,1,2,0,4,2]+compile_note(41,2,inst)[:-1]+[4,1,2,0,0]
        self.run_program(programs,False)
        self.run_program([1,1,0,1,2,0,1,3,0,1,4,0,4,1,2,100,2,160,2,200,2,255,4,1,2,0,0],True)

    def run_program(self,programs,burst):
        metrics = {}
        for batch in [0,1]:
            for elapsed in [1,16]:
                for manual in [0,1]:
                    exe=(ROOT/'build/sys/user/sndtest.exe').read_bytes()
                    z,since=self.start({'SNDTEST.EXE':exe},
                            (f'/fs/sndtest.exe phrase {batch} {elapsed} {manual}'+(' burst' if burst else '')+'\r').encode())
                    intervals,marks=self.profiled(z,lambda z:'phrase PASS' in self.trace(z,since),
                                                   budget=30_000_000, code_ranges=tick_code_ranges(str(ROOT/'build/sys/user/sndtest/sndtest.map')))
                    self.assertIn('phrase PASS',self.trace(z,since))
                    ticks,_,_,_=split_ticks(self.collect(z,since))
                    actual=ticks[::2]
                    self.assertEqual(len(actual),40)
                    model=SndModel(exact_wait=True)
                    for voice in [0,4]:
                        model.programs[voice] = programs
                        model.install(voice)
                    expected=[model.tick(elapsed) for _ in range(40)]
                    self.assertEqual(actual,expected)
                    costs=intervals[1::2]
                    metrics[batch,elapsed,manual]=costs
                    print('phrase metrics: burst=%d batch=%d elapsed=%d internal=%d max-library=%d max-app=%d max-wall=%d' %
                          (burst,batch,elapsed,manual,max(costs),max(self.profile_app_intervals[1::2]),max(b-a for a,b in zip(marks[::2],marks[1::2]))))
                phrase=metrics[batch,elapsed,0]; reference=metrics[batch,elapsed,1]
                for tick,(cost,baseline) in enumerate(zip(phrase,reference)):
                    self.assertLessEqual(cost,baseline*110//100+256,(batch,elapsed,tick))
                if elapsed==1:
                    self.assertLessEqual(max(phrase),22500)

@require((ROOT/'build/sys/user/sndtest.exe').exists(), 'run make')
class TestPhrasePublication(unittest.TestCase):
    def test_iff_descriptor_and_sample_boundary_irq(self):
        from tests.cpu_fixture import flat_machine, flat_memory
        from tests.z80sim import read_symbols
        import sys
        sys.path.insert(0,str(ROOT/'tools'))
        import exepack
        exe=(ROOT/'build/sys/user/sndtest.exe').read_bytes()
        h=exepack.parse_header(exe)
        syms=read_symbols(str(ROOT/'build/sys/user/sndtest/sndtest.map'))
        entry=syms['_snd_phrase_publish']
        payload=exe[h['primary_payload_offset']:h['primary_payload_offset']+h['image_size']]
        code=payload[entry-256:entry-256+100]
        sample=entry+code.index(bytes([0xed,0x57]))
        # Includes every instruction boundary between sentinel store and DI.
        abi=(ROOT/'abi/kos/rt.h').read_text()
        self.assertIn('#define KOS_IRQ_LAST_SOURCE 0xFE06u',abi)
        self.assertIn('#define KOS_IRQ_NO_SOURCE   0xFFu',abi)
        self.assertIn(bytes([0x32,6,0xfe]),code)
        boundaries=[(None,0),(sample,1),(sample+2,1),(sample+2,3)]
        for enabled in [False,True]:
            for boundary,arrivals in boundaries:
                for attach in [False,True]:
                    with self.subTest(enabled=enabled,boundary=boundary,attach=attach):
                        z=flat_machine(bytes(65536));mem=flat_memory(z)
                        mem[256:256+len(payload)]=payload
                        mem[syms['_snd_desc_page']]=0xe0
                        mem[0xc0e0:0xc0e2]=bytes([0,0xe9])
                        # Real IM2 acceptance/RETI; mirrors production IRQ-first
                        # sentinel store, no descriptor/tick mutation in this ISR.
                        # The dedicated ISR has EI;NOP;RETI: consume the simulator's
                        # modeled EI deferral before returning to the same DI edge.
                        # This permits repeated genuine IM2 arrivals; it preserves
                        # the production sentinel protocol, not ISR cycle identity.
                        mem[0xe900:0xe90c]=bytes([0xf5,0x3e,1,0x32,6,0xfe,0xf1,0xfb,0,0xed,0x4d,0])
                        z.pc=entry;z.sp=0xf000;z.push16(0xffff)
                        z.a=0;z.de=0xe800 if attach else 0
                        z.iff1=z.iff2=enabled;z.im=2;z.i=0xc0
                        injected=0
                        for _ in range(1000):
                            if z.pc==0xffff:break
                            if boundary is not None and z.pc==boundary and injected < arrivals:
                                # Z80 LD A,I IRQ boundary erratum is not modeled by
                                # z80sim: force the documented false-negative P/V
                                # then execute an actual IM2 handler to test repair.
                                if boundary==sample+2:z.f &= ~4
                                z.assert_int(0xe0);injected+=1
                            z.step()
                        if enabled: self.assertEqual(injected,arrivals)
                        self.assertEqual((z.pc,z.sp),(0xffff,0xf000))
                        self.assertEqual((z.iff1,z.iff2),(enabled,enabled))
                        self.assertEqual(mem[syms['_snd_phrase_owned']],int(attach))
                        self.assertEqual(mem[syms['_snd_voice_active']],int(attach))
                        self.assertEqual(mem[0xe003:0xe005].tobytes(),bytes([0,0xe8]) if attach else bytes([0,0]))

@require((ROOT/'build/sys/user/sndstress.exe').exists(), 'run make')
class TestPhraseStress(SndReplay):
    def test_ztr_with_128_glyph_rows_for_600_timer_ticks(self):
        import re
        for rate in [50,60]:
            for batch in [0,1]:
                exe=(ROOT/'build/sys/user/sndstress.exe').read_bytes()
                song=(ROOT/'tests/snd/fixtures/RunawayCircuit.ztr').read_bytes()
                z,since=self.start({'STRESS.EXE':exe,'RUN.ZTR':song},
                                  f'/fs/stress.exe /fs/run.ztr {rate} {batch}\r'.encode())
                self.run_to_pattern(z,r'sndstress: ticks [^\n]+\n',since=since,budget=100_000_000)
                transcript=self.trace(z,since)
                match=re.search(r'sndstress: ticks (\d+) rows (\d+) underruns (\d+) overruns (\d+) missed (\d+)',transcript)
                self.assertIsNotNone(match,transcript[-1000:])
                ticks,rows,under,over,missed=map(int,match.groups())
                self.assertGreaterEqual(ticks,600)
                self.assertGreater(rows,0)
                self.assertEqual((under,over,missed),(0,0,0),(rate,batch,match.group()))
                print('stress rate%d batch%d: %s'%(rate,batch,match.group()))

@require((ROOT/'build/sys/user/sndmatrix.exe').exists(), 'run make')
class TestSoundTimingMatrix(SndReplay):
    def test_formats_rates_and_output_modes(self):
        import sys
        sys.path.insert(0,str(ROOT/'UserSoftware/SNTracker/tools'))
        import fur2ztr
        from tests.z80sim import CPU_HZ
        import json
        results=[]
        exe=(ROOT/'build/sys/user/sndmatrix.exe').read_bytes()
        for rate in [50,60]:
            song=fur2ztr.decode_ztr((ROOT/'tests/snd/fixtures/RunawayCircuit.ztr').read_bytes()).song
            song.tick_rate=rate
            ztr=fur2ztr.encode_ztr(song)
            zvg=bytearray((ROOT/'tests/snd/fixtures/run-shortwaits.zvg').read_bytes());zvg[5]=rate
            for batch in [0,1]:
                for kind,data in [('manual',b''),('ztr',ztr),('vgc',bytes(zvg))]:
                    z,since=self.start({'MATRIX.EXE':exe,'SONG.BIN':data},
                                      f'/fs/matrix.exe {kind} {rate} {batch} /fs/song.bin\r'.encode())
                    intervals,marks=self.profiled(z,lambda z:'overruns 0\n' in self.trace(z,since),
                        budget=50_000_000,code_ranges=tick_code_ranges(str(ROOT/'build/sys/user/sndmatrix/sndmatrix.map'),zvg=True,ztr=True))
                    self.assertIn(f'sndmatrix: PASS rate {rate} overruns 0',self.trace(z,since))
                    self.assertEqual(len(marks),240)
                    library=max(intervals[1::2]);app=max(self.profile_app_intervals[1::2])
                    wall=max(b-a for a,b in zip(marks[::2],marks[1::2]))
                    self.assertLess(wall,CPU_HZ//rate,(rate,batch,kind,wall))
                    result=dict(rate=rate,batch=batch,format=kind,library=library,application=app,
                                wall=wall,deadline=CPU_HZ//rate)
                    results.append(result);print('timing matrix:',result)
        out=ROOT/'build/host/snd/timing-matrix.json'
        out.parent.mkdir(parents=True,exist_ok=True)
        out.write_text(json.dumps(results,indent=2)+'\n')

class TestSoundFixtureStacks(SndReplay):
    def test_manual_and_memory_ztr_stack_reserve(self):
        import sys,json
        sys.path.insert(0,str(ROOT/'tools'))
        import exepack
        rows=[]
        for name in ['sndmanual','ztrmem']:
            exe=(ROOT/'build/sys/user'/(name+'.exe')).read_bytes()
            header=exepack.parse_header(exe)
            z,since=self.start({'PROBE.EXE':exe},b'/fs/probe.exe\r')
            self.profiled(z,lambda z:name+': PASS' in self.trace(z,since),
                          program_entry=0x100+header['entry_offset'])
            used=0xE000-self.profile_app_stack_min
            self.assertLessEqual(used+8,384,name)
            rows.append(dict(name=name,application_stack=used,with_async_reserve=used+8,allocated=384))
        (ROOT/'build/host/snd/stack-matrix.json').write_text(json.dumps(rows,indent=2)+'\n')
        print('fixture stacks:',rows)

@require((ROOT/'build/sys/user/sndparse.exe').exists(), 'run make')
class TestPhraseParserCost(SndReplay):
    def test_target_width_and_cost_per_token(self):
        from tests.z80sim import read_symbols
        import re,json
        syms=read_symbols(str(ROOT/'build/sys/user/sndparse/sndparse.map'))
        rel=(ROOT/'build/sys/user/sdk/snd/snd_phrase_parse.rel').read_text()
        size=int(re.search(r'A _CODE size ([0-9A-F]+)',rel)[1],16)
        offset=int(re.search(r'S _snd_phrase_parse Def([0-9A-F]+)',rel)[1],16)
        base=syms['_snd_phrase_parse']-offset
        z,since=self.start({'PARSE.EXE':(ROOT/'build/sys/user/sndparse.exe').read_bytes()},
                          b'/fs/parse.exe\r')
        intervals,marks=self.profiled(z,lambda z:'sndparse: PASS tokens 5' in self.trace(z,since),
                        code_ranges=[(base,base+size)])
        self.assertEqual(len(marks),2)
        result=dict(tokens=5,parser_tstates=intervals[1],tstates_per_token=intervals[1]/5,
                    mapped_application=self.profile_app_intervals[1],wall=marks[1]-marks[0],
                    code_start=base,code_end=base+size)
        (ROOT/'build/host/snd/parser-profile.json').write_text(json.dumps(result,indent=2)+'\n')
        print('parser profile:',result)
