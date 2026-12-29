; State ownership: common gate registers/DAT block are single-depth syscall
; transition state. A detached user return lives in its process record.
; Mirror/control/cache cells have fixed addresses and kernel lifetime; no page
; allocator may own them. Cached high byte zero invalidates identity, not pages.

; -----------------------------------------------------------------------------
; KonaOS mapping state and gates: the Zephyr-80 implementation.
;
; The syscall gate's
; common state, the DAT state (mirrors, control, the working bank's image),
; the processes' DAT images, the DAT routines the mapping operations call,
; and the fatal path.  Transition state is common memory (logical
; E000h-FFFFh, shared by entries 7 and 15). Only the running home image
; is fixed, so a driver may displace the full process page.
;
; Each process has one 8-byte DAT image (in its DATA5 record):
; entry 0 is its page-0 page, entries 1-6 its other pages, entry 7 the
; common page.  _kos_dat_running names the running process's image; the
; working bank holds it unless a zone of the program shows a view or an
; activation (kernel/memory/view_ops.asm) or a syscall body loaded
; another image.
; -----------------------------------------------------------------------------

	.module mapping
	.include "hardware.inc"
	.include "memory.inc"
	.include "map_ops.inc"

	.globl __kos_mode_fault
	.globl kos_gate_saved_sp
	.globl kos_gate_saved_context
	.globl kos_gate_result_hl
	.globl kos_gate_result_a
	.globl kos_gate_result_c
	.globl kos_gate_saved_iff
	.globl kos_gate_saved_a
	.globl kos_gate_stack
	.globl kos_gate_stack_top
	.globl _early_console_init
	.globl _panic

	.area _COMMON

; ----------------------------------------------------------------------
; Routine: kos_dat_restore
; Purpose:
;   Restore abstract mapping value and close a program syscall crossing.
; Entry:
;   A=0 system or nonzero working; common code/stack, IRQs masked.
; Exit:
;   System selected for zero; nonzero restores saved caller image/page0 when
;   gate open, selects working and closes gate.
; Clobbers:
;   AF only observable; BC/HL saved locally, DE/IX/IY and alternate sets
;   untouched.
; Stack:
;   Existing common stack supports local saves/calls; no SP switch.
; Mapping:
;   Common remains mapped while system entry0 changes; image
;   dereference/load requires system context on open crossing.
; Interrupts:
;   No DI/EI; caller owns exclusion and restoration. NMI never remaps.
; Implementation walkthrough:
;   1. Zero selects system immediately. 2. For program return with open
;   gate, compare saved image identity and reload working if needed. 3.
;   Select working before restoring system page0, then clear open flag.
;   Closed crossings only select working; no validation/rollback.
; ----------------------------------------------------------------------
kos_dat_restore::
	; Phase 1: split system selection from returning to a program.
	or	a
	jr	nz,dat_restore_program
	push	bc
	KOS_MAP_SYSTEM
	pop	bc
	ret
dat_restore_program:
	push	bc
	ld	a,(kos_gate_open)
	or	a
	jr	nz,dat_restore_close
	ld	a,#KOS_DAT_CTL_WORKING
	KOS_DAT_SELECT
	pop	bc
	ret
	; Phase 2: restore saved working image only when cache differs.
dat_restore_close:
	push	hl
	ld	hl,(kos_gate_saved_image)
	ld	a,(KOS_DAT_CACHED)
	cp	l
	jr	nz,dat_restore_load
	ld	a,(KOS_DAT_CACHED + 1)
	cp	h
	jr	z,dat_restore_loaded
dat_restore_load:
	call	kos_dat_load_working
	; Phase 3: select working before returning system page0 and closing gate.
dat_restore_loaded:
	pop	hl
	ld	a,#KOS_DAT_CTL_WORKING
	KOS_DAT_SELECT
	ld	a,(kos_gate_saved_page0)
	KOS_DAT_REMAP 0
	xor	a
	ld	(kos_gate_open),a
	pop	bc
	ret

; Macro: DAT_LOAD_ENTRY
; Loader expansion: n=working slot0..7, HL=image cursor. AF/BC clobbered, HL
; unchanged. KOS_DAT_SET writes entry8+n mirror before OUT; caller invalidates
; cached identity before all eight expansions and publishes after them. System
; mapping and masked IRQs required.
	.macro	DAT_LOAD_ENTRY n
	ld	a,(hl)
	KOS_DAT_SET KOS_DAT_ENTRIES+n
	.endm

; ----------------------------------------------------------------------
; Routine: kos_dat_load_working
; Purpose:
;   Install eight working pages and publish their cached identity last.
; Entry:
;   HL=valid readable image[8], system selected, IRQs masked.
; Exit:
;   Entries8..15 match image; KOS_DAT_CACHED=entry HL.
; Clobbers:
;   AF; preserves HL, BC, DE, IX/IY and alternate registers.
; Stack:
;   Saved HL/BC words beyond CALL frame locally; not a whole-path/NMI
;   maximum.
; Mapping:
;   Working context must not be selected; image, code, stack remain visible.
; Interrupts:
;   No IFF change; caller masks IRQs; mirrors precede OUT for instruction-
;   boundary NMI.
; Implementation walkthrough:
;   1. Save HL and clear cache high byte. 2. Install ascending entries
;   through DAT_LOAD_ENTRY, mirror before each OUT. 3. Restore HL and
;   publish full pointer after entry15. No validation or recoverable
;   refusal.
; ----------------------------------------------------------------------
kos_dat_load_working::
	; Phase 1: retain source identity and invalidate it before writes.
	push	hl
	push	bc			; one stable-stack save for the batch
	xor	a
	ld	(KOS_DAT_CACHED + 1),a
	; Phase 2: install all eight slots in order, mirror first.
	DAT_LOAD_ENTRY 0
	inc	hl
	DAT_LOAD_ENTRY 1
	inc	hl
	DAT_LOAD_ENTRY 2
	inc	hl
	DAT_LOAD_ENTRY 3
	inc	hl
	DAT_LOAD_ENTRY 4
	inc	hl
	DAT_LOAD_ENTRY 5
	inc	hl
	DAT_LOAD_ENTRY 6
	inc	hl
	DAT_LOAD_ENTRY 7
	; Phase 3: publish pointer only after final hardware entry write.
	pop	bc
	pop	hl
	ld	(KOS_DAT_CACHED),hl
	ret

; ----------------------------------------------------------------------
; Routine: kos_dat_enter
; Purpose:
;   Select running home image as working context.
; Entry:
;   System selected, _kos_dat_running valid, IRQs masked, common code/stack.
; Exit:
;   Working selected; cached identity is running image.
; Clobbers:
;   AF; HL and BC saved, DE/IX/IY and alternate sets untouched.
; Stack:
;   Existing common frame, temporary saves and nested loader call; no
;   switch.
; Mapping:
;   Compare full identity before reload; executing code/stack must survive
;   selecting working.
; Interrupts:
;   Caller owns DI/EI; no IFF change here.
; Implementation walkthrough:
;   1. Read running-image pointer and compare cache. 2. Reload all pages
;   only on mismatch. 3. Restore registers and select working. No NULL/page
;   validation or rollback.
; ----------------------------------------------------------------------
kos_dat_enter::
	; Phase 1: compare full running-image identity with installed cache.
	push	hl
	ld	hl,(_kos_dat_running)
	ld	a,(KOS_DAT_CACHED)
	cp	l
	jr	nz,dat_enter_load
	ld	a,(KOS_DAT_CACHED + 1)
	cp	h
	jr	z,dat_enter_loaded
	; Phase 2: fill working entries only when identity differs.
dat_enter_load:
	call	kos_dat_load_working
	; Phase 3: recover caller registers before selecting working.
dat_enter_loaded:
	pop	hl
	push	bc
	ld	a,#KOS_DAT_CTL_WORKING
	KOS_DAT_SELECT
	pop	bc
	ret

; ----------------------------------------------------------------------
; Routine: kos_dat_gate_close
; Purpose: retire the current page-zero loan before abandoning a gate.
; Entry: system selected, IRQs masked, common stack, no live page-zero borrower.
; Exit: original system page zero visible, no open crossing. Closed is a no-op.
; Clobbers: AF, BC. No pushes, no IFF change. NMI never changes DAT.
; Implementation walkthrough: test the loan, restore the mirror before the
; hardware write and invalidate the loan only after both agree.
kos_dat_gate_close::
	ld	a,(kos_gate_open)
	or	a
	ret	z
	ld	a,(kos_gate_saved_page0)
	KOS_DAT_REMAP 0
	xor	a
	ld	(kos_gate_open),a
	ret

; ----------------------------------------------------------------------
; Routine: __kos_mode_fault
; Purpose:
;   Fatal common path for unsupported system-context gate entry.
; Entry:
;   Common executable, common RAM writable.
; Exit:
;   Tail-enters panic with mapping assertion string; no return expected.
; Clobbers:
;   SP, HL and console/panic callees; no preservation contract.
; Stack:
;   Replaces SP with common boot stack, abandoning old continuation.
; Mapping:
;   Common code/string/stack remain visible; does not repair DAT.
; Interrupts:
;   Faulting gate has masked IRQs; panic masks before halt, NMI is separate.
; Implementation walkthrough:
;   1. Abandon unusable gate stack ownership by selecting common boot SP. 2.
;   Initialize early serial path. 3. Pass common diagnostic to panic; no
;   attempted gate unwind.
; ----------------------------------------------------------------------
__kos_mode_fault::
	; Phase 1: abandon gate continuation and claim common boot stack.
	ld	sp,#KOS_STACK_INIT_SP
	; Phase 2: establish resident diagnostics before fatal tail transfer.
	call	_early_console_init
	ld	hl,#_kos_str_mode_fault
	; Phase 3: no recovery or return to unsupported crossing.
	jp	_panic

_kos_str_mode_fault:
	.asciz	"mapping assertion failed"

; ---------------------------------------------------------------------------
; Gate state (common RAM).  Single-depth: the gate runs masked and never
; nests. The first block holds register/IFF state; the second is DAT state
; the syscall crossing saves (KOS_MAP_GATE_ENTER) and puts back
; (kos_dat_restore).
; ---------------------------------------------------------------------------
	.area _COMMON_DATA

_kos_gate_saved_sp::
kos_gate_saved_sp::
	.ds	2
kos_gate_saved_context::		; the caller's mapping value (its page 0)
_kos_gate_saved_context::
	.ds	1
_kos_gate_result_hl::
kos_gate_result_hl::
	.ds	2
kos_gate_result_a::
	.ds	1
kos_gate_result_c::
	.ds	1
_kos_gate_saved_iff::
kos_gate_saved_iff::
	.ds	1
kos_gate_saved_a::
	.ds	1
; The single active loan and its exact caller image.
kos_gate_dat::
kos_gate_saved_page0::		; system entry 0 before the call
	.ds	1
kos_gate_saved_image::		; the caller's working image: its current
_kos_gate_saved_image::		; mapping, views and activations included
	.ds	2
kos_gate_open::			; 1 while a crossing is open (0 at boot:
	.db	0			; the common page is copied from ROM)
_kos_gate_image::
kos_gate_image::		; the caller's bank when no image matched it
	.ds	KOS_DAT_ENTRIES
kos_gate_dat_end::
kos_gate_stack::
	.ds	KOS_GATE_STACK_SIZE - 8
_kos_gate_abi::		; entry.asm pushes BC, DE, IX, IY here
	.ds	8
kos_gate_stack_top::

	.area _DATA

; Running home remains visible during a multi-page copy even when the
; source window obscures the record page. Invalidate cache before rebinding.
_process_home::
	.ds	KOS_DAT_ENTRIES
_process_home_end::
_kos_dat_running::
	.ds	2

; The DAT state at its fixed address (memory.inc): the mirrors of both
; banks, the control mirror and the working bank's image.
	.area _DAT_STATE (ABS)
	.org KOS_DAT_STATE_BASE
kos_dat_state::
	.ds	KOS_DAT_STATE_SIZE
