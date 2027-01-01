; The lock of the screen place, kos/screen.h.

	.module screen_try
	.globl _kos_screen_try

KOS_SCREEN_BASE = 0xEF40		; kos/screen.h

	.area _CODE

; ----------------------------------------------------------------------
; Routine: _kos_screen_try
; Purpose:
;   Take the lock in common memory. One instruction reads and clears it, so
;   no other program can come in between.
; Entry:
;   None.
; Exit:
;   A=1 taken, A=0 another program has it.
; Clobbers:
;   AF, HL
; Stack:
;   Caller return only.
; Mapping:
;   The place is in common memory and always visible.
; Interrupts:
;   IFF unchanged. No handler uses the lock.
; ----------------------------------------------------------------------
_kos_screen_try::
	ld	hl,#KOS_SCREEN_BASE
	srl	(hl)
	ld	a,#0
	rla
	ret
