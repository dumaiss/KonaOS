; -----------------------------------------------------------------------------
; KonaOS libkos: the banked-call adapter, Zephyr-80 Mk2.
;
; A program marks a function in a CODE segment `__banked` and calls it
; like any other.  SDCC then emits
;
;	ld	e, #b_<fn>	; the bank ordinal of the definition's segment
;	ld	hl, #_<fn>	; the entry, linked at its zone's base
;	call	___sdcc_bcall_ehl
;
; with every argument on the stack.  A `__banked` definition reads its
; arguments at fixed offsets from its entry stack pointer: SP+0..1 is the
; address its RET pops, SP+2 and SP+3..4 are reserved, and the first
; argument starts at SP+5.  The adapter therefore spends exactly three
; bytes between its entry and the transfer: the one-byte slot holds the
; activation's cookie, the two-byte slot is the return address of the
; jump.  Results come back in A (8 bits), DE (16) and DEHL (32) with the
; flags; the caller clears the arguments.
;
; Ordinal 0 is a definition in permanent code: a plain call, no view, no
; lookup.  Ordinal n is the CODE view cached for it at startup
; (vcall.asm kos_vcall_init, from the placer's _kos_bank_segments), and
; the call is the veneer engine's ENTER and LEAVE (RST 28h, docs/abi.md
; section 8.3): one activation per call, the caller's return address in
; the two bytes above the cookie.  An ordinal with no view or a refused
; ENTER or LEAVE runs no target: the fatal exit of vcall.asm.
; -----------------------------------------------------------------------------

	.module kos_bcall

	.globl ___sdcc_bcall_ehl
	.globl kos_vc_target
	.globl kos_vc_banks
	.globl kos_vc_bad_segment
	.globl kos_vc_enter_refused
	.globl kos_vc_leave_refused

OP_ENTER    = 3		; KOS_VIEW_OP_ENTER
OP_LEAVE    = 4		; KOS_VIEW_OP_LEAVE
VC_SEGMENTS = 8

	.area _CODE

; E = the bank ordinal, HL = the entry.
___sdcc_bcall_ehl::
	ld	a,e
	or	a
	jr	z,bcall_plain
	ld	(kos_vc_target),hl
	dec	a			; ordinal 1-8 -> its CODE view
	cp	#VC_SEGMENTS
	jp	nc,kos_vc_bad_segment
	add	a,#<kos_vc_banks
	ld	l,a
	adc	a,#>kos_vc_banks
	sub	l
	ld	h,a
	ld	a,(hl)
	or	a
	jp	z,kos_vc_bad_segment
	ld	l,a
	ld	h,#OP_ENTER
	rst	0x28
	jp	c,kos_vc_enter_refused
	ld	a,l
	push	af
	inc	sp			; the one-byte slot: the cookie
	ld	hl,(kos_vc_target)
	call	bcall_jump		; the two-byte slot: this return
	dec	sp
	pop	bc			; B = the cookie
	push	af			; the result: A, the flags, DE, HL
	push	hl
	push	de
	ld	l,b
	ld	h,#OP_LEAVE
	rst	0x28
	jp	c,kos_vc_leave_refused
	pop	de
	pop	hl
	pop	af
	ret

; Ordinal 0: the same three bytes, a plain call.
bcall_plain:
	dec	sp
	call	bcall_jump
	inc	sp
	ret

bcall_jump:
	jp	(hl)
