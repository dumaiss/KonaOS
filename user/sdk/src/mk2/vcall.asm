; -----------------------------------------------------------------------------
; KonaOS libkos: the veneer engine (architecture 7.2), Zephyr-80 Mk2.
;
; A placed program calls into a CODE segment through a veneer the placer
; generates (tools/exeplace.py), one per target, in permanent code:
;
;	__vn<fn>::
;	call	kos_vcall
;	.db	<segment>	; the CODE segment's container id, 1-8
;	.dw	<fn>		; the target, linked at its zone's base
;
; The caller made an ordinary call to the veneer, so its arguments are in
; registers (A, BC, DE, HL) and on the stack above its return address.
; kos_vcall keeps both exactly: it saves the registers, finds the CODE view
; the loader prepared for the segment in a permanent cache (filled once by
; kos_vcall_init, no syscall on a call), checks its frame stack, enters the
; view (RST 28h EXEC ENTER, docs/abi.md section 8.3), moves the caller's
; return address and the activation's cookie onto the frame stack, puts
; its own epilogue where the caller's return was and enters the target with
; the registers back.  The callee sees the stack its caller built, so both
; SDCC cleanup conventions hold.  The epilogue keeps A, the flags, DE and
; HL (8-, 16- and 32-bit results), leaves exactly its cookie (EXEC LEAVE)
; and only then takes the caller's return address back: a caller's code
; hidden by the call is never fetched while hidden.  A call into the
; caller's own zone (A -> B -> A, or A -> A) is another activation.
;
; A segment with no view, a refused ENTER or LEAVE, or calls nested deeper
; than the frame stack run no target: the program exits with KOS_EFAULT
; through the raw EXIT gate, flushing nothing (no typed value can be
; invented for an arbitrary signature); kos_vcall_fault holds the reason
; (KOS_VC_FAULT_*) and the refused operation's error.  The __banked
; adapter (bcall.asm) shares the cache and these exits.
;
; Reentrancy.  The register scratch is used only while entering and
; leaving; calls nest through the frame stack.  An event handler and all
; it reaches are permanent and never call a veneer (the kernel refuses
; ENTER inside a handler), so nothing reenters the scratch.
; -----------------------------------------------------------------------------

	.module kos_vcall

	.globl kos_vcall
	.globl _kos_vcall_init
	.globl _kos_bank_segments
	.globl kos_vc_target
	.globl kos_vc_banks
	.globl kos_vc_bad_segment
	.globl kos_vc_enter_refused
	.globl kos_vc_leave_refused
	.globl _kos_vcall_fault
	.globl _kos_scratch

SYS_EXIT        = 0x00
SYS_SEG_INFO    = 0x26
KOS_EFAULT      = 0x0C
KOS_SEG_KIND_CODE = 3
SEG_INFO_KIND   = 2		; struct kos_seg_info (abi/kos/seg.h)
SEG_INFO_VIEW   = 7
OP_ENTER        = 3		; KOS_VIEW_OP_ENTER
OP_LEAVE        = 4		; KOS_VIEW_OP_LEAVE
VC_SEGMENTS     = 8		; container ids 1-8
VC_DEPTH        = 16		; nested veneer calls
VC_FRAME        = 3		; the caller's return address, the cookie

; kos_vcall_fault's reason byte.
KOS_VC_FAULT_SEGMENT = 1	; the id names no CODE segment's view
KOS_VC_FAULT_DEPTH   = 2	; nested deeper than the frame stack
KOS_VC_FAULT_ENTER   = 3	; EXEC ENTER refused (error byte: its error)
KOS_VC_FAULT_LEAVE   = 4	; EXEC LEAVE refused (error byte: its error)

	.area _CODE

; void kos_vcall_init(void);  startup, before the first veneer or __banked
; call: an empty frame stack, then one SEG_INFO per CODE segment (the
; nonzero entries of the placer's compiler bank table, _kos_bank_segments:
; entry n - 1 is the segment of SDCC bank ordinal n) for the view the
; loader prepared, cached per segment id and per ordinal.  Clobbers AF,
; BC, DE, HL.
_kos_vcall_init::
	ld	hl,#vc_frames
	ld	(vc_fp),hl
	ld	hl,#_kos_bank_segments
	ld	de,#kos_vc_banks
	ld	b,#VC_SEGMENTS
init_next:
	ld	a,(hl)			; the ordinal's segment, 0 if none
	or	a
	jr	z,init_store
	push	bc
	push	de
	push	hl
	ld	(_kos_scratch),a	; the block in the low-window scratch
	ld	hl,#_kos_scratch + 4	; (argument blocks live in 0100h-1FFFh):
	ld	(_kos_scratch + 2),hl	; {segment, reserved, buffer}, the record
	xor	a
	ld	(_kos_scratch + 1),a
	ld	hl,#_kos_scratch
	ld	a,#SYS_SEG_INFO
	rst	0x30
	ld	c,#0
	jr	c,init_view		; no such segment: no view
	ld	a,(_kos_scratch + 4 + SEG_INFO_KIND)
	cp	#KOS_SEG_KIND_CODE
	jr	nz,init_view
	ld	a,(_kos_scratch + 4 + SEG_INFO_VIEW)
	ld	c,a
init_view:
	ld	a,(_kos_scratch)	; vc_views[segment - 1] = the view
	add	a,#<(vc_views - 1)
	ld	l,a
	adc	a,#>(vc_views - 1)
	sub	l
	ld	h,a
	ld	(hl),c
	ld	a,c
	pop	hl
	pop	de
	pop	bc
init_store:
	ld	(de),a			; kos_vc_banks[ordinal - 1]
	inc	de
	inc	hl
	djnz	init_next
	ret

kos_vcall::
	ld	(vc_hl),hl
	ld	(vc_de),de
	ld	(vc_bc),bc
	ld	(vc_a),a
	pop	hl			; the veneer's segment and target
	ld	a,(vc_fp)
	cp	#<vc_frames_end		; exact: the frame stack is 48 bytes
	jr	z,vc_deep
	ld	a,(hl)
	inc	hl
	ld	e,(hl)
	inc	hl
	ld	d,(hl)
	ld	(kos_vc_target),de
	dec	a			; segment 1-8 -> its CODE view
	cp	#VC_SEGMENTS
	jr	nc,kos_vc_bad_segment
	add	a,#<vc_views
	ld	l,a
	adc	a,#>vc_views
	sub	l
	ld	h,a
	ld	a,(hl)
	or	a
	jr	z,kos_vc_bad_segment
	ld	l,a
	ld	h,#OP_ENTER
	rst	0x28
	jr	c,kos_vc_enter_refused
	ld	a,l			; the cookie
	pop	de			; the caller's return address
	ld	hl,(vc_fp)
	ld	(hl),e
	inc	hl
	ld	(hl),d
	inc	hl
	ld	(hl),a
	inc	hl
	ld	(vc_fp),hl
	ld	hl,#vc_return		; the callee returns here
	push	hl
	ld	hl,(kos_vc_target)
	push	hl
	ld	hl,(vc_hl)
	ld	de,(vc_de)
	ld	bc,(vc_bc)
	ld	a,(vc_a)
	ret				; enter the target

vc_return:
	ld	(vc_hl),hl
	ld	(vc_de),de
	push	af
	ld	hl,(vc_fp)
	dec	hl
	ld	l,(hl)			; the cookie
	ld	h,#OP_LEAVE
	rst	0x28
	jr	c,kos_vc_leave_refused
	ld	hl,(vc_fp)
	dec	hl
	dec	hl
	ld	d,(hl)
	dec	hl
	ld	e,(hl)			; the caller's return, its code shown
	ld	(vc_fp),hl
	pop	af
	push	de
	ld	hl,(vc_hl)
	ld	de,(vc_de)
	ret

vc_deep:
	ld	a,#KOS_VC_FAULT_DEPTH
	jr	vc_fatal
kos_vc_bad_segment::
	ld	a,#KOS_VC_FAULT_SEGMENT
	jr	vc_fatal
kos_vc_enter_refused::
	ld	(_kos_vcall_fault + 1),a
	ld	a,#KOS_VC_FAULT_ENTER
	jr	vc_fatal
kos_vc_leave_refused::
	ld	(_kos_vcall_fault + 1),a
	ld	a,#KOS_VC_FAULT_LEAVE
; The fatal exit: SYS_EXIT {status = KOS_EFAULT}, nothing else run.
vc_fatal:
	ld	(_kos_vcall_fault),a
	ld	hl,#KOS_EFAULT
	ld	(vc_hl),hl
	ld	hl,#vc_hl
	ld	a,#SYS_EXIT
	rst	0x30
	di				; SYS_EXIT never returns
vc_stop:
	halt
	jr	vc_stop

	.area _DATA

_kos_vcall_fault::
	.ds	2			; the reason, the refused error
vc_hl:
	.ds	2
vc_de:
	.ds	2
vc_bc:
	.ds	2
vc_a:
	.ds	1
kos_vc_target::
	.ds	2
vc_fp:
	.ds	2
vc_views:
	.ds	VC_SEGMENTS		; per segment id: its CODE view, 0 none
kos_vc_banks::
	.ds	VC_SEGMENTS		; per bank ordinal: its CODE view
vc_frames:
	.ds	VC_DEPTH * VC_FRAME
vc_frames_end:
