; gate.asm: SDK entry contracts and ordered implementation below.

	.module kos_gate

	.globl _exit
	.globl _getinfo
	.globl _kos_syscall
	.globl _reboot
	.globl _exe_runtime_error
	.globl _kos_exit_flush
	.globl _kos_scratch

SYS_EXIT    = 0x00
SYS_GETINFO = 0x04
SYS_REBOOT  = 0x0C

	.area _CODE

; ----------------------------------------------------------------------
; Routine: _exit
; Purpose:
;   Attempt buffered output then terminate the current process with its
;   saved status.
; Entry:
;   HL=status; shared low scratch and permanent exit code/stack.
; Exit:
;   No return; flush failures ignored, raw EXIT; unexpected return traps
;   DI/HALT.
; Clobbers:
;   AF, BC, DE, HL and IY via flush callbacks and syscall
; Stack:
;   Retains two bytes of status on the permanent caller stack across
;   both flush callbacks. No local SP switch.
; Mapping:
;   Code, referenced data and stack must be visible in current process
;   mapping; no local DAT writes.
; Interrupts:
;   RST30 gate owns normal mapping/IFF restoration. Unexpected carry-clear
;   nonreturning operation traps DI/HALT.
; Invariants:
;   The flushes can issue syscalls using the same scratch as EXIT.
;   Only publish status in scratch after the final callback returns.
; Implementation walkthrough:
;   1. Keep the caller's status on the permanent stack.
;   2. Attempt console and stream output, ignoring all failures.
;   3. Restage status and transfer to teardown. Trap an unexpected return.
; ----------------------------------------------------------------------
_exit::
	; Phase 1 — Keep the status independent of shared syscall scratch.
	push	hl
	; Phase 2 — Both callbacks may use scratch.
	call	_kos_exit_flush
	; Phase 3 — The event trampoline preserves scratch across delivery.
	pop	hl
	ld	(_kos_scratch),hl
	ld	a,#SYS_EXIT
	ld	hl,#_kos_scratch
	rst	0x30
	; SYS_EXIT never returns; trap a kernel contract violation.
	di
001$:
	halt
	jr	001$

; ----------------------------------------------------------------------
; Routine: _reboot
; Purpose:
;   Request controller reset and return only a carried refusal.
; Entry:
;   Shared low scratch and valid caller stack.
; Exit:
;   DE=-errno on carried refusal; successful controller reset does not
;   return.
; Clobbers:
;   AF, HL, DE
; Stack:
;   Uses permanent caller stack until nonreturning kernel transition; no
;   local SP switch.
; Mapping:
;   Code, referenced data and stack must be visible in current process
;   mapping; no local DAT writes.
; Interrupts:
;   RST30 gate owns normal mapping/IFF restoration. Unexpected carry-clear
;   nonreturning operation traps DI/HALT.
; Invariants:
;   Returning nucleus reports ENODEV/EBUSY/EIO. Unexpected carry-clear return
;   traps DI/HALT; no direct ROM jump or local hardware quiesce.
; Implementation walkthrough:
;   1. Issue reset request through nucleus, not a local ROM jump.
;   2. Only carried refusal returns; unexpected accepted return traps.
;   3. Convert carried errno to signed16 DE for caller.
; ----------------------------------------------------------------------
_reboot::
	; Phase 1 — Issue reset request through nucleus, not a local ROM jump.
	ld	hl,#_kos_scratch
	ld	a,#SYS_REBOOT
	rst	0x30
	; Phase 2 — Only carried refusal returns; unexpected accepted return traps.
	jr	c,002$
	; SYS_REBOOT accepted never returns; trap a kernel contract violation.
	di
001$:
	halt
	jr	001$
002$:
	; Phase 3 — Convert carried errno to signed16 DE for caller.
	ld	e,a
	xor	a
	sub	e
	ld	e,a
	sbc	a,a
	ld	d,a
	ret

; ----------------------------------------------------------------------
; Routine: _getinfo
; Purpose:
;   Copy six-byte process metadata from shared scratch to caller output.
; Entry:
;   HL=writable six-byte record; direct output pointer validity is caller
;   precondition.
; Exit:
;   DE=6 after scratch-to-output copy, or negative carried errno.
; Clobbers:
;   AF, BC, DE, HL
; Stack:
;   Uses caller CALL/return stack; no local stack selection. Local pushes and
;   callee cleanup are described in Entry/Exit and adjacent code.
; Mapping:
;   Code, referenced data and stack must be visible in current process
;   mapping; no local DAT writes.
; Interrupts:
;   No local DI/EI; RST30 restores caller saved map/IFF. Shared low-data
;   scratch/requests require serialized wrapper use.
; Invariants:
;   Save output pointer at scratch+8 outside six-byte record. Shared scratch
;   serialized; no local IFF or DAT change beyond syscall restoration.
; ----------------------------------------------------------------------
_getinfo::
	ld	(_kos_scratch+8),hl
	ld	a,#SYS_GETINFO
	ld	hl,#_kos_scratch
	rst	0x30
	jp	c,_exe_runtime_error
	ld	de,(_kos_scratch+8)
	ld	hl,#_kos_scratch
	ld	bc,#6
	ldir
	ld	de,#6
	ret

; ----------------------------------------------------------------------
; Routine: _kos_syscall
; Purpose:
;   int kos_syscall(unsigned char number, void *block): one RST 30h system
;   call for the SDK's C wrappers (bind, exec, xmem, ...).
; Entry:
;   A = selector, DE = argument block, wholly inside 0100h..1FFFh
;   (sdcccall(1)).
; Exit:
;   DE = the primary result, or -errno on carry. WAIT can also return
;   a high-bit child status. Use _kos_wait_gate to retain its outcome.
; Clobbers:
;   AF, HL (DE is the result).  The gate preserves BC, IX and IY.
; Stack:
;   Caller stack; the gate switches stacks itself and returns on this one.
; Mapping:
;   The block lies in the process's low window; no DAT write here.
; Interrupts:
;   No DI/EI here; the gate restores the caller's IFF.
; ----------------------------------------------------------------------
_kos_syscall::
	ex	de,hl
	rst	0x30
	jp	c,_exe_runtime_error
	ex	de,hl
	ret

	.area _DATA
_kos_exec_ran::
	.ds 1

	.area _CODE
; Routine: _kos_exec_gate
; Purpose: Keep launch success separate from every bit of the child result.
; Entry: Low kos_scratch contains a checked START request. Caller cleared ran.
; Exit: DE=status and ran=1, or DE=-errno and ran=0.
; Clobbers: AF, DE, HL.
; Stack: Ordinary caller return word. RST owns the kernel stack switch.
; Mapping: Permanent caller and flag. WAIT restores the suspended mapping.
; Interrupts: No local IFF changes. Foreground only, no recursive requests.
; Implementation walkthrough:
; 1. Enter START with the permanent argument block.
; 2. Test carry before modifying flags. Refusals use the runtime errno path.
; 3. Save success independently and deliver the unmodified word.
_kos_exec_gate::
	; Phase 1. Suspend only after staging the complete invitation.
	ld	hl,#_kos_scratch
	ld	a,#0x05
	rst	0x30
	; Phase 2. A set sign bit in HL has no bearing on launch.
	jp	c,_exe_runtime_error
	; Phase 3. START writes a wait token into the same permanent block.
	; A completed child may already be waiting for collection.
; Routine: _kos_wait_gate
; Purpose: collect a direct child without treating a signed status as errno.
; Entry: permanent six-byte wait request, ran cleared. Fall through from
; START or CALL on a permanent user stack with no active SDK staging loan.
; Exit: DE=status and ran set, or DE=-errno with ran clear.
; Clobbers: AF, DE, HL. WAIT restores caller SP, mapping and IFF.
_kos_wait_gate::
	ld	hl,#_kos_scratch
	ld	a,#0x16
	rst	0x30
	jp	c,_exe_runtime_error
	ld	a,#1
	ld	(_kos_exec_ran),a
	ex	de,hl
	ret
