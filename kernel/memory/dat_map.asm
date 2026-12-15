; One-way working-bank transfer and the serialized system page-zero exchange.
	.module dat_map
	.include "hardware.inc"
	.include "memory.inc"
	.include "map_ops.inc"

	.globl _kos_system_page_zero_swap
	.globl _kos_personality_switch
	.globl _kos_personality_switch_end
	.globl _kos_dat_running

	; The mirrors of entries 0-15 share one high byte (INC E steps
	; one, as in KOS_DAT_SET_NEXT).
	.ifgt	(KOS_DAT_SYSTEM & 0xFF) + 16 - 0x100
	.error	1
	.endif

	.area _CODE

; ----------------------------------------------------------------------
; Routine: _kos_personality_switch
; Purpose:
;   Complete one-way personality DAT takeover.
; Entry:
;   HL=pages[8], DE=entry; validated by SYS_PERSONALITY, IRQ/NMI sources
;   stopped, IRQs masked.
; Exit:
;   Next fetch at entry in working mapping, IM1; no return.
; Clobbers:
;   AF, BC, DE, HL; SP saved words consumed, no preservation interface.
; Stack:
;   Pops entry/list before final select; inherited SP is not a promised
;   personality stack.
; Mapping:
;   Fixed code, system selected; remap copy windows from running home image
;   so list-backed system pages remain accessible. Entry-2 writable and
;   outside this routine.
; Interrupts:
;   IM1 set while masked. No EI; NMI source must be quiesced.
; Implementation walkthrough:
;   1. Save entry/list and normalize system copy windows to running
;   pages5/6. 2. Load eight working entries without selecting them and
;   recover entry. 3. Write final OUT at entry-2, set IM1 and jump to it;
;   next fetch comes from new mapping. No returning cleanup or validation.
; ----------------------------------------------------------------------
_kos_personality_switch::
	; Phase 1: retain entry/list while reclaiming copy windows from running image.
	push	de			; the entry
	push	hl			; the pages
	ld	hl,(_kos_dat_running)
	ld	de,#KOS_DAT_COPY_SRC_ENTRY
	add	hl,de			; the program's page 5
	ld	a,(hl)
	KOS_DAT_SET KOS_DAT_COPY_SRC_ENTRY
	inc	hl
	ld	a,(hl)
	KOS_DAT_SET KOS_DAT_COPY_DST_ENTRY
	pop	hl
	; Phase 2: install all working pages while fixed system code still runs.
	KOS_DAT_LOAD_WORKING
	pop	hl
	; Phase 3: all stack reads finished; final OUT executes at entry minus two.
	dec	hl
	dec	hl			; HL = the entry - 2
	im	1
	ld	a,#KOS_DAT_CTL_WORKING
	KOS_DAT_SELECT_VIA
_kos_personality_switch_end::

; Routine: _kos_system_page_zero_swap
; A = new system slot-0 page, A returns the former mirror page. Caller owns
; the page-zero span and a stable code/stack outside page zero. Exchange one
; mirror before the matching DAT OUT. IRQ prepares and restores slots 3–6;
; NMI never remaps and both the old and new page zero have compatible vectors.
; AF/BC/D/HL volatile. No IFF or SP change.
_kos_system_page_zero_swap::
	ld hl,#KOS_DAT_SYSTEM
	ld d,(hl)
	ld (hl),a
	ld bc,#0
	out (c),a
	ld a,d
	ret
