	.module kos_extent_gate

	.globl _kos_scratch
	.globl _kos_exec_ran
	.globl _exe_runtime_error

	.area _CODE

; Routine: _kos_exec_extent_gate
; Purpose: Execute a bounded image and preserve refusal separately from status.
; Entry: Permanent kos_scratch contains the full request and kos_exec_ran is 0.
; Exit: DE is the exact child status with ran=1, or -errno with ran=0.
; Clobbers: AF, DE, HL.
; Stack: Ordinary caller return word. RST owns the kernel stack switch.
; Mapping: The gate restores the caller's working map after suspension.
; Interrupts: No local IFF change. Foreground only; scratch is serialized.
; Implementation walkthrough:
; 1. Enter with the distinct bounded selector and permanent argument block.
; 2. Test carry immediately. Preserve every bit of the completed result.
_kos_exec_extent_gate::
	ld	hl,#_kos_scratch
	ld	a,#0x14
	rst	0x30
	jp	c,_exe_runtime_error
	ld	a,#1
	ld	(_kos_exec_ran),a
	ex	de,hl
	ret
