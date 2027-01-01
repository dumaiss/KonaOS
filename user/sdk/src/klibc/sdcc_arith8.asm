; sdcc_arith8.asm: SDK entry contracts and ordered implementation below.

	.module kos_sdcc_arith8

	.globl __divuchar
	.globl __moduchar
	.globl _kos_divuint
	.globl _kos_moduint

	.area _CODE

; ----------------------------------------------------------------------
; Routine: __divuchar
; Purpose:
;   Return the quotient of two unsigned8 values.
; Entry:
;   A=dividend, L=divisor, both unsigned8, under SDCC ABI.
; Exit:
;   DE=quotient; zero divisor ends the program.
; Clobbers:
;   AF, BC, DE, HL
; Stack:
;   Uses caller CALL/return stack; no local stack selection.
; Mapping:
;   Code, referenced data and stack must be visible in current process
;   mapping; no local DAT writes.
; Interrupts:
;   No local DI/EI or IM instruction. Alternate registers are not locally
;   touched.
; Invariants:
;   Widen both operands, then a single JP into the 16-bit helper with the
;   exact caller frame retained.
; ----------------------------------------------------------------------
__divuchar::
	ld	e,l
	ld	l,a
	xor	a
	ld	h,a
	ld	d,a
	jp	_kos_divuint
; ----------------------------------------------------------------------
; Routine: __moduchar
; Purpose:
;   Return the remainder of two unsigned8 values.
; Entry:
;   A=dividend, L=divisor, both unsigned8, under SDCC ABI.
; Exit:
;   DE=remainder; zero divisor ends the program.
; Clobbers:
;   AF, BC, DE, HL
; Stack:
;   Uses caller CALL/return stack; no local stack selection.
; Mapping:
;   Code, referenced data and stack must be visible in current process
;   mapping; no local DAT writes.
; Interrupts:
;   No local DI/EI or IM instruction. Alternate registers are not locally
;   touched.
; Invariants:
;   Widen both operands, then a single JP into the 16-bit helper with the
;   exact caller frame retained.
; ----------------------------------------------------------------------
__moduchar::
	ld	e,l
	ld	l,a
	xor	a
	ld	h,a
	ld	d,a
	jp	_kos_moduint
