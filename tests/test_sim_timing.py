"""Documented total instruction clocks from the Zilog Z80 CPU User Manual."""

import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(__file__))

from cpu_fixture import flat_machine
from simcore.core import Profile
from z80sim import opcode_cost

CODE = 0x8000
TARGET = 0x8123
STACK = 0xF000
S, Z, H, PV, N, C = 0x80, 0x40, 0x10, 0x04, 0x02, 0x01
CONDITIONS = ("NZ", "Z", "NC", "C", "PO", "PE", "P", "M")
CONDITION_FLAGS = (Z, Z, C, C, PV, PV, S, S)
STACK_BYTES = b"\xa5\x5a\x23\x81"


def machine(code, *, pc=CODE, flags=0, **registers):
    z = flat_machine()
    for offset, byte in enumerate(code):
        z.wr((pc + offset) & 0xFFFF, byte)
    for offset, byte in enumerate(STACK_BYTES, STACK - 2):
        z.wr(offset, byte)
    z.pc = pc
    z.sp = STACK
    z.f = flags
    for name, value in registers.items():
        setattr(z, name, value)
    return z


class InstructionTiming(unittest.TestCase):
    def step_with_cost(self, z):
        fields = ("pc", "sp", "f", "b", "cycles", "tstates")
        before = tuple(getattr(z, field) for field in fields)
        reported = opcode_cost(z)
        self.assertEqual(tuple(getattr(z, field) for field in fields), before)
        z.step()
        self.assertEqual(reported, z.tstates - before[-1])

    def assert_step_clock(self, z, elapsed):
        self.assertEqual(z.cycles, 1)
        self.assertEqual(z.tstates, elapsed)

    def conditional_forms(self, mnemonic, opcode, operand, timings, *, count=8):
        for cc, name in enumerate(CONDITIONS[:count]):
            for taken in (False, True):
                with self.subTest(op=mnemonic, condition=name, taken=taken):
                    flag_set = taken == bool(cc & 1)
                    flags = H | N | (CONDITION_FLAGS[cc] if flag_set else 0)
                    code = (opcode + 8 * cc, *operand)
                    z = machine(code, flags=flags)
                    self.step_with_cost(z)

                    fallthrough = CODE + len(code)
                    destination = CODE - 2 if mnemonic == "JR" else TARGET
                    sp = STACK
                    stack = STACK_BYTES
                    if taken and mnemonic == "RET":
                        sp += 2
                    elif taken and mnemonic == "CALL":
                        sp -= 2
                        stack = fallthrough.to_bytes(2, "little") + stack[2:]
                    self.assertEqual(z.pc, destination if taken else fallthrough)
                    self.assertEqual(z.sp, sp)
                    self.assertEqual(z.f, flags)
                    self.assertEqual(bytes(z.rd(addr) for addr in range(STACK - 2, STACK + 2)), stack)
                    self.assert_step_clock(z, timings[taken])

    def test_ret_cc(self):
        self.conditional_forms("RET", 0xC0, (), (5, 11))

    def test_jr_cc(self):
        self.conditional_forms("JR", 0x20, (0xFC,), (7, 12), count=4)

    def test_jp_cc(self):
        self.conditional_forms("JP", 0xC2, (0x23, 0x81), (10, 10))

    def test_call_cc(self):
        self.conditional_forms("CALL", 0xC4, (0x23, 0x81), (10, 17))

    def test_djnz(self):
        for b, remaining, pc, elapsed in (
            (0, 255, CODE, 13), (2, 1, CODE, 13), (1, 0, CODE + 2, 8)
        ):
            with self.subTest(b=b, remaining=remaining):
                z = machine((0x10, 0xFE), b=b, flags=S | Z | H | PV | N | C)
                self.step_with_cost(z)
                self.assertEqual((z.b, z.pc, z.sp, z.f),
                                 (remaining, pc, STACK, S | Z | H | PV | N | C))
                self.assert_step_clock(z, elapsed)

    def test_bit_memory(self):
        addr = 0x9123
        for form, prefix, elapsed, regs in (
            ("(HL)", (0xCB,), 12, {"h": addr >> 8, "l": addr & 0xFF}),
            ("(IX+d)", (0xDD, 0xCB, 0xFB), 20, {"ix": addr + 5}),
            ("(IY+d)", (0xFD, 0xCB, 0x05), 20, {"iy": addr - 5}),
        ):
            for bit in range(8):
                for is_set in (False, True):
                    with self.subTest(form=form, bit=bit, is_set=is_set):
                        code = (*prefix, 0x46 + 8 * bit)
                        z = machine(code, flags=S | Z | PV | N | C, **regs)
                        value = (1 << bit) if is_set else (0xFF ^ (1 << bit))
                        z.wr(addr, value)
                        self.step_with_cost(z)
                        expected = H | C
                        if not is_set:
                            expected |= Z | PV
                        elif bit == 7:
                            expected |= S
                        self.assertEqual((z.pc, z.sp, z.f, z.rd(addr)),
                                         (CODE + len(code), STACK, expected, value))
                        self.assert_step_clock(z, elapsed)

    def test_indexed_bit_opcode_wraps_and_displacement_is_not_an_opcode(self):
        z = machine((0xDD, 0xCB, 0x46, 0x7E), pc=0xFFFD, ix=0x9000, flags=C)
        z.wr(0x9046, 0x80)
        self.step_with_cost(z)
        self.assertEqual((z.pc, z.sp, z.f, z.rd(0x9046)), (1, STACK, S | H | C, 0x80))
        self.assert_step_clock(z, 20)

    def test_register_bit_and_indexed_rotate_controls(self):
        for name, code, elapsed in (
            ("BIT 0,A", (0xCB, 0x47), 8),
            ("RLC (IX+0)", (0xDD, 0xCB, 0, 0x06), 23),
            ("RLC (IY+0)", (0xFD, 0xCB, 0, 0x06), 23),
        ):
            with self.subTest(op=name):
                z = machine(code, a=1, ix=0x9000, iy=0x9000)
                z.wr(0x9000, 1)
                self.step_with_cost(z)
                self.assertEqual((z.pc, z.sp), (CODE + len(code), STACK))
                self.assertEqual(z.rd(0x9000), 1 if name.startswith("BIT") else 2)
                self.assert_step_clock(z, elapsed)

    def test_run_and_profile_observe_the_same_clock_as_step(self):
        # INC B; DJNZ -2 (terminal); BIT 0,(IX-1) on a mapped SRAM page.
        z = machine((0x04, 0x10, 0xFE, 0xDD, 0xCB, 0xFF, 0x46), ix=0x9001)
        z.wr(0x9000, 1)
        profile = Profile(z, 1).attach()
        profile.state.enabled = 1
        try:
            self.assertEqual(z.run(3), ("limit", 3))
        finally:
            profile.detach()
        self.assertEqual((z.pc, z.sp, z.cycles, z.tstates), (CODE + 7, STACK, 3, 32))
        self.assertEqual(sum(profile.state.cls_t[0]), 32)


if __name__ == "__main__":
    unittest.main()
