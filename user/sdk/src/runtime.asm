; runtime.asm: SDK entry contracts and ordered implementation below.

	.module kos_runtime

	.globl _exe_runtime_error
	.globl _kos_scratch
	.globl kos_scratch

	.area _CODE

; ----------------------------------------------------------------------
; Routine: _exe_runtime_error
; Purpose:
;   Convert positive errno to signed16 SDK result.
; Entry:
;   A=positive errno.
; Exit:
;   DE=-errno16-bit; no memory changes.
; Clobbers:
;   AF, DE
; Stack:
;   Uses caller CALL/return stack; no local stack selection. Local pushes and
;   callee cleanup are described in Entry/Exit and adjacent code.
; Mapping:
;   Code, referenced data and stack must be visible in current process
;   mapping; no local DAT writes.
; Interrupts:
;   No local DI/EI or IM instruction; called target/service may have its own
;   interrupt contract. Alternate registers are not locally touched.
; Invariants:
;   Tail entry uses existing caller return on stack; no SP switch, IRQ or
;   mapping operation; BC/HL/IX/IY and alternate sets untouched.
; ----------------------------------------------------------------------
_exe_runtime_error::
	ld	e,a
	ld	d,#0
	xor	a
	sub	e
	ld	e,a
	ld	a,#0
	sbc	a,d
	ld	d,a
	ret

; Declare ordinary BSS after code even in NO_CRT0 programs.  The linker
; fixes _KOS_SDK_DATA at its independent low address, so it must not alter
; the normal _CODE -> _RCONST -> _DATA placement order.
	.area _RCONST
	.area _DATA

; Program-owned gate-visible singleton state: the 16-byte typed overlay of
; the RST 30h argument blocks (kos_internal.h, union kos_syscall_block).
; The namespace blocks in nsgate.asm complete the linked 45-byte section.
; Foreground wrappers serialize staging/reply lifetime; the event trampoline
; saves this section, with a fixed 45-byte capacity the linked layout
; checks.  The channel call (RST 20h) stages nothing here: its message
; lives in the caller's registers (ipcgate.asm).
	.area _KOS_SDK_DATA

; Gate-visible state: scratch 16.  The object and namespace blocks live
; beside it in nsgate.asm; the two areas together are the 45 bytes kos.mk
; places before executable code, loaded as writable zeroes.
_kos_scratch::
kos_scratch::
	.ds	16
