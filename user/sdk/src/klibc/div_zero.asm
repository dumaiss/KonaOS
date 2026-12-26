; div_zero.asm: SDK entry contracts and ordered implementation below.

	.module kos_div_zero

	.globl _kos_div_zero
	.globl _exit

DIV_ZERO_STATUS	.equ	129		; 128 + 1, as in Modula-2 programs

	.area _CODE

; ----------------------------------------------------------------------
; Routine: _kos_div_zero
; Purpose:
;   End the program: an integer division or remainder had divisor zero.
; Entry:
;   Reached by jump or call from any 16/32-bit division helper.
; Exit:
;   No return; _exit flushes output and terminates with status 129.
; Clobbers:
;   Not applicable; control never comes back.
; Stack:
;   Uses the caller's stack for _exit. What the helpers left there is
;   discarded with the process.
; Mapping:
;   _exit is permanent; this code may be in any mapped segment.
; Interrupts:
;   No local DI/EI. An event handler may arrive here, a real-time (NMI)
;   handler must not divide by an unchecked value, as it may not exit.
; Invariants:
;   Status 129 is shared with KonaM2's DIV and MOD by zero.
; ----------------------------------------------------------------------
_kos_div_zero::
	ld	hl,#DIV_ZERO_STATUS
	jp	_exit
