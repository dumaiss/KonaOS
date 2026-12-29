; sdcc_arith8_signed.asm: SDK entry contracts and ordered implementation below.

	.module kos_sdcc_arith8_signed

	.globl __divschar
	.globl __divsuchar
	.globl __divuschar
	.globl __modschar
	.globl __modsuchar
	.globl __moduschar
	.globl _kos_divsint
	.globl _kos_modsint

	.area _CODE

; ----------------------------------------------------------------------
; Routine: __divschar
; Purpose:
;   Return the signed quotient of signed8 by signed8.
; Entry:
;   A=signed8 dividend, L=signed8 divisor, under SDCC ABI.
; Exit:
;   DE=signed quotient; zero divisor ends the program.
; Clobbers:
;   AF, BC, DE, HL per C helper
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
__divschar::
	ld	e,l
	ld	l,a
	rlca
	sbc	a,a
	ld	h,a
	ld	a,e
	rlca
	sbc	a,a
	ld	d,a
	jp	_kos_divsint
; ----------------------------------------------------------------------
; Routine: __divsuchar
; Purpose:
;   Return the signed quotient of unsigned8 by signed8.
; Entry:
;   A=unsigned8 dividend, L=signed8 divisor, under SDCC ABI.
; Exit:
;   DE=signed quotient; zero divisor ends the program.
; Clobbers:
;   AF, BC, DE, HL per C helper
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
__divsuchar::
	ld	e,l
	ld	l,a
	ld	h,#0
	ld	a,e
	rlca
	sbc	a,a
	ld	d,a
	jp	_kos_divsint
; ----------------------------------------------------------------------
; Routine: __divuschar
; Purpose:
;   Return the signed quotient of signed8 by unsigned8.
; Entry:
;   A=signed8 dividend, L=unsigned8 divisor, under SDCC ABI.
; Exit:
;   DE=signed quotient; zero divisor ends the program.
; Clobbers:
;   AF, BC, DE, HL per C helper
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
__divuschar::
	ld	e,l
	ld	l,a
	rlca
	sbc	a,a
	ld	h,a
	ld	d,#0
	jp	_kos_divsint
; ----------------------------------------------------------------------
; Routine: __modschar
; Purpose:
;   Return the signed remainder of signed8 by signed8.
; Entry:
;   A=signed8 dividend, L=signed8 divisor, under SDCC ABI.
; Exit:
;   DE=signed remainder; zero divisor ends the program.
; Clobbers:
;   AF, BC, DE, HL per C helper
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
__modschar::
	ld	e,l
	ld	l,a
	rlca
	sbc	a,a
	ld	h,a
	ld	a,e
	rlca
	sbc	a,a
	ld	d,a
	jp	_kos_modsint
; ----------------------------------------------------------------------
; Routine: __modsuchar
; Purpose:
;   Return the signed remainder of unsigned8 by signed8.
; Entry:
;   A=unsigned8 dividend, L=signed8 divisor, under SDCC ABI.
; Exit:
;   DE=signed remainder; zero divisor ends the program.
; Clobbers:
;   AF, BC, DE, HL per C helper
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
__modsuchar::
	ld	e,l
	ld	l,a
	ld	h,#0
	ld	a,e
	rlca
	sbc	a,a
	ld	d,a
	jp	_kos_modsint
; ----------------------------------------------------------------------
; Routine: __moduschar
; Purpose:
;   Return the signed remainder of signed8 by unsigned8.
; Entry:
;   A=signed8 dividend, L=unsigned8 divisor, under SDCC ABI.
; Exit:
;   DE=signed remainder; zero divisor ends the program.
; Clobbers:
;   AF, BC, DE, HL per C helper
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
__moduschar::
	ld	e,l
	ld	l,a
	rlca
	sbc	a,a
	ld	h,a
	ld	d,#0
	jp	_kos_modsint
