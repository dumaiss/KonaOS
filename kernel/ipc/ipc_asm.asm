; Prepared driver transitions and interrupt dispatch.
	.module ipc_asm
	.include "hardware.inc"
	.include "memory.inc"
	.include "map_ops.inc"
	.include "kernel/runtime/fastcopy.inc"
	.include "view_layout.inc"
	.include "view_core.inc"
	.include "bindings.inc"
	.globl sr_views,sr_view_lookup,sr_code_depth,sr_data5_depth,sr_data6_depth
	.globl sr_data5_top,sr_data6_top,sr_pinned_open
	.globl sr_code_driver_enter,sr_code_driver_leave
	.globl sr_data5_driver_open,sr_data5_open,sr_data6_open
	.globl sr_data5_driver_close
	.globl sr_data6_close_resident,sr_previous_data6,sr_map_data6

	.globl _ipc_invoke, _ipc_invoke_here
	.globl _endpoint_for,_ipc_invoke_endpoint,_ipc_call_file
	.globl _ipc_call_owner,_ipc_call_depth
	.globl kos_driver_stack, kos_driver_stack_top
	.globl ipc_asm_begin, ipc_asm_end
	.globl _ipc_irq_trampoline
	.globl _irq_handler_entry, _irq_handler_context, _ipc_irq_active
	.globl _irq_handler_pages
	.globl irq_saved_sp,irq_saved_context,_irq_active_source
	.globl sr_map_code3_out,sr_map_code4_out,sr_map_data5_out,sr_map_data6_out
	.globl copy_dst_out,copy_src_out,copy_restore_src_out,copy_restore_dst_out
	.globl copy_pending_old

DRIVER_DATA5_BIT = 1 << ((KOS_BIND_DRIVER_STATE_DATA_ID >> 3) - 3)
DRIVER_DATA6_BIT = 1 << ((KOS_BIND_DRIVER_EXTENSION_DATA_ID >> 3) - 3)

	.macro IPC_DRIVER_CODE
	ld	c,l
	ld	a,c
	rrca
	rrca
	add	a,#KOS_DRIVER_CODE_PAGE_BIAS
	ld	e,a
	inc	a
	ld	d,a
	.endm

	.area _CODE

ipc_asm_begin::

; Routine: _ipc_sr_enter
; HL = generated CODE ID and a canonical DATA mask. Return DEHL: E is the
; acquired DATA mask (or bit 7 plus errno), D is the former DATA5 page and HL
; is the former CODE pair. Carry means refusal. AF/BC/DE/HL and alternate AF
; volatile. Balanced leave consumes the token. Unwind uses the same shared
; activation records and abandons the token on stable storage.
; Check CODE depth, affected DATA and the live stack before any publication.
; Capture prior actual pages on the serialized caller's stable stack.
; Keep entry IFF unchanged.
_ipc_sr_enter::
	ld	a,(sr_code_depth)
	cp	#SR_CODE_CAPACITY
	jr	c,ipc_sr_capture
	ld	a,#0x80 + SR_ENOSPC
	ld	e,a
	scf
	ret
ipc_sr_capture:
	ex	af,af'			; retain the preflighted CODE depth
	ld	de,(KOS_DAT_SYSTEM + 3)
	push	de
	ld	a,(KOS_DAT_SYSTEM + 5)
	push	af
	dec	h
	jr	nz,ipc_sr_both

	; Primary-only needs one checked DATA admission. Code was preflighted,
	; so no second admission can fail once DATA has entered.
	ld	a,(sr_data5_top)
	cp	#KOS_BIND_DRIVER_STATE_DATA_ID
	jr	nz,ipc_sr_primary_missing
	ld	e,#0
	jp	ipc_sr_code
ipc_sr_primary_missing:
	; An inactive primary cannot contain a live driver stack. A nested
	; private-stack caller retains primary above; other callers use the
	; fixed nucleus, gate or boot stack. The extension has its own check.
	push	hl
	ld	e,#KOS_DRIVER_STATE_PAGE
	ld	bc,#(DRIVER_DATA5_BIT * 256 + KOS_BIND_DRIVER_STATE_DATA_ID)
	call	sr_data5_driver_open
	pop	hl
	jp	c,ipc_sr_refusal
	IPC_DRIVER_CODE
	ex	af,af'
	call	sr_code_driver_enter
	pop	de
	ld	e,#1
	pop	hl
	ret

ipc_sr_both:
	inc	h
	; Both DATA apertures must pass before either can publish or remap.
	ld	e,#0
	bit	0,h
	jr	z,ipc_sr_check6
	ld	a,(sr_data5_top)
	cp	#KOS_BIND_DRIVER_STATE_DATA_ID
	jr	z,ipc_sr_check6
	ld	a,(sr_data5_depth)
	cp	#SR_DATA_CAPACITY
	jp	nc,ipc_sr_full
	ld	a,(sr_pinned_open)
	and	#DRIVER_DATA5_BIT
	jp	nz,ipc_sr_busy
	set	0,e
ipc_sr_check6:
	bit	1,h
	jr	z,ipc_sr_check_sp
	ld	a,(sr_data6_top)
	cp	#KOS_BIND_DRIVER_EXTENSION_DATA_ID
	jr	z,ipc_sr_check_sp
	ld	a,(sr_data6_depth)
	cp	#SR_DATA6_CAPACITY
	jp	nc,ipc_sr_full
	ld	a,(sr_pinned_open)
	and	#DRIVER_DATA6_BIT
	jp	nz,ipc_sr_busy
	set	1,e
ipc_sr_check_sp:
	ld	a,e
	or	a
	jr	z,ipc_sr_code
	ld	c,e
	ex	de,hl
	ld	hl,#0
	add	hl,sp
	ld	a,h
	ex	de,hl
	ld	e,c
	cp	#0xA0
	jr	c,ipc_sr_commit
	cp	#0xE0
	jr	c,ipc_sr_busy
ipc_sr_commit:
	push	hl
	push	de
	bit	0,e
	jr	z,ipc_sr_open6
	ld	a,(sr_views + KOS_BIND_DRIVER_STATE_DATA_ROW + KOS_VIEW_PAGES)
	ld	e,a
	ld	bc,#(DRIVER_DATA5_BIT * 256 + KOS_BIND_DRIVER_STATE_DATA_ID)
	call	sr_data5_open
ipc_sr_open6:
	pop	de
	push	de
	bit	1,e
	jr	z,ipc_sr_recover_inputs
	ld	a,(sr_views + KOS_BIND_DRIVER_EXTENSION_DATA_ROW + KOS_VIEW_PAGES)
	ld	e,a
	ld	bc,#(DRIVER_DATA6_BIT * 256 + KOS_BIND_DRIVER_EXTENSION_DATA_ID)
	call	sr_data6_open
ipc_sr_recover_inputs:
	pop	de
	pop	hl
ipc_sr_code:
	ld	a,e
	push	af
	IPC_DRIVER_CODE
	ex	af,af'
	call	sr_code_driver_enter
	pop	bc
	pop	de
	ld	e,b
	pop	hl
	ret
ipc_sr_full:
	ld	a,#SR_ENOSPC
	jr	ipc_sr_refusal
ipc_sr_busy:
	ld	a,#SR_EBUSY
ipc_sr_refusal:
	pop	bc
	pop	hl
	or	#0x80
	ld	e,a
	scf
	ret

; Routine: _ipc_sr_leave
; DEHL = successful paired admission token. Pop only the acquired DATA scopes.
; CODE and DATA5 restore the captured mirror vectors directly. DATA6 restores
; its shared frame predecessor. AF/BC/DE/HL and alternate AF volatile.
; SP and entry IFF are preserved.
_ipc_sr_leave::
	ex	de,hl
	push	hl
	call	sr_code_driver_leave
	pop	de
	bit	1,e
	jr	z,ipc_sr_close5
	push	de
	ld	b,#DRIVER_DATA6_BIT
	call	sr_data6_close_resident
	call	sr_previous_data6
	call	sr_map_data6
	pop	de
ipc_sr_close5:
	bit	0,e
	ret	z
	ld	e,d
	ld	b,#DRIVER_DATA5_BIT
	jp	sr_data5_driver_close


; ----------------------------------------------------------------------
; Routine: _ipc_invoke
;
; Purpose:
;   Dispatch true outermost driver call on fixed 512-byte stack.
; Entry:
;   HL target,DE frame; entries 3..6 already mapped; single saved-SP cell
;   requires serialized outermost entry.
; Exit:
;   DE driver result, original nucleus SP restored; nested calls use
;   ipc_invoke_here.
; Clobbers:
;   HL/DE and target caller-saved registers; alternate sets unused
;   locally.
; Stack:
;   Save nucleus SP, select fixed driver stack, call target then restore
;   nucleus SP before RET.
; Mapping:
;   Fixed code/state/stack visible; no local DAT write.
; Interrupts:
;   No local DI/EI; caller/target own entry policy.
;
; Implementation walkthrough:
;   1. Save true outermost nucleus SP before selecting fixed driver stack.
;   2. Dispatch visible frame on driver stack; nested entries use separate
;   path.
;   3. Restore original continuation stack before RET; no local IFF/DAT
;   change.
; ----------------------------------------------------------------------
	; Phase 1 — Save true outermost nucleus SP before selecting fixed driver
	; stack.
_ipc_invoke::
	ld	(_ipc_saved_sp),sp
	ld	sp,#kos_driver_stack_top
	; Phase 2 — Dispatch visible frame on driver stack; nested entries use
	; separate path.
	call	ipc_enter		; the dispatch returns here, DE = result
	; Phase 3 — Restore original continuation stack before RET; no local
	; IFF/DAT change.
	ld	sp,(_ipc_saved_sp)
	ret

; ---------------------------------------------------------------------------
; int16_t ipc_invoke_here(uint16_t entry, struct kos_ipc_frame *frame);
;
; A nested call: the driver stack is already active, so only the CALL
; happens: the dispatch entry returns straight to the caller.  Same result
; convention. The caller has already installed the target's prepared mapping.
; ---------------------------------------------------------------------------
_ipc_invoke_here::
; ----------------------------------------------------------------------
; Routine: ipc_enter
;
; Purpose:
;   Shared indirect driver entry, alias ipc_invoke_here.
; Entry:
;   HL executable target, DE visible frame. Required views and SP are live.
; Exit:
;   Target sees HL=frame and returns DE result to original continuation.
; Clobbers:
;   DE/HL and target caller-saved registers; alternate sets unused
;   locally.
; Stack:
;   Exchange registers, push target then RET into it; no stack switch.
; Mapping:
;   No local DAT write. Caller owns the prepared scope and frame lifetime.
; Interrupts:
;   No local DI/EI; target contract applies.
; ----------------------------------------------------------------------
ipc_enter:
	ex	de,hl			; DE = entry, HL = frame
	push	de
	ret				; enter the driver dispatch

; ----------------------------------------------------------------------
; Routine: _ipc_irq_trampoline
;
; Purpose:
;   Dispatch a claimed IRQ in its prepared mapping on the nucleus ISR stack.
; Entry:
;   HL validated source, IRQs masked, fixed code/state/ISR stack visible.
; Exit:
;   No-handler leaves mappings/active untouched. Claimed path restores
;   saved mirror pages and clears active, rather than restoring prior
;   active value.
; Clobbers:
;   Main registers and handler caller-saved registers; IX preserved by
;   handler ABI, alternate sets unused locally.
; Stack:
;   Use current ISR stack for saved pages/context and CALL frames; no
;   switch.
; Mapping:
;   Save entries 3..6 then force handler backing with mirror-first writes. Restore saved
;   mirrors, which may differ from interrupted transient hardware byte.
; Interrupts:
;   No local EI; caller owns complete register/IFF restoration and RETI.
;
; Implementation walkthrough:
;   1. Resolve claimed handler/context; absent entry returns before state
;   mutation.
;   2. Publish restricted IRQ mode and save interrupted mirror pages.
;   3. Run the handler after forcing its full prepared mapping.
;   4. After restoring saved entries clear IRQ mode and return to
;   executive RETI owner.
; ----------------------------------------------------------------------
	; Phase 1 — Resolve claimed handler/context; absent entry returns before
	; state mutation.
_ipc_irq_trampoline::
	ld	a,l			; the source, validated by api_irq_claim
	add	a,a
	ld	c,a
	ld	b,#0			; BC = source * 2
	ld	hl,#_irq_handler_entry
	add	hl,bc
	ld	e,(hl)
	inc	hl
	ld	d,(hl)			; DE = the handler
	ld	a,d
	or	e
	ret	z			; no handler claimed
	ld	hl,#_irq_handler_context
	add	hl,bc
	ld	c,(hl)
	inc	hl
	ld	b,(hl)			; BC = its context
	push	de			; handler target
	push	bc			; callback context
	call	ipc_irq_pending_map
	ex	(sp),hl			; HL = callback, stack top = repair word
	pop	bc
	pop	de
	push	bc			; intended mirror byte and mirror address low
	ld	b,h
	ld	c,l
	ld	a,#1
	; Phase 2 — Publish restricted IRQ mode and save interrupted mirror pages.
	ld	(_ipc_irq_active),a
	ld	hl,(KOS_DAT_SYSTEM + 5)
	push	hl			; entries 5, 6
	ld	hl,(KOS_DAT_SYSTEM + 3)
	push	hl			; entries 3, 4
	push	bc			; callback context; fixed ISR stack survives remaps
	exx
	ld	a,(_irq_active_source)
	add	a,a
	add	a,a
	ld	c,a
	ld	b,#0
	ld	hl,#_irq_handler_pages
	add	hl,bc
	ld	e,(hl)
	inc	hl
	ld	d,(hl)
	inc	hl
	push	de
	ld	e,(hl)
	inc	hl
	ld	d,(hl)
	push	de
	exx
	pop	hl
	ex	(sp),hl		; HL = entries 3,4; stacked = entries 5,6
	ld	a,l
	KOS_DAT_SET 3
	ld	a,h
	KOS_DAT_SET 4
	pop	hl
	ld	a,l
	KOS_DAT_SET 5
	ld	a,h
	KOS_DAT_SET 6
	pop	hl			; callback context, balanced before handler
	; Phase 3 — Run only after forcing the prepared map.
	call	ipc_irq_enter
	pop	hl
	ld	a,l
	KOS_DAT_SET 3
	ld	a,h
	KOS_DAT_SET 4
	pop	hl
	ld	a,l
	KOS_DAT_SET 5
	ld	a,h
	KOS_DAT_SET 6
	pop	de
	ld	a,e
	or	a
	jr	z,ipc_irq_done
	ld	l,e
	ld	h,#>KOS_DAT_SYSTEM
	ld	(hl),d			; leave the original pending OUT to foreground
ipc_irq_done:
	; Phase 4 — After restoring saved entries clear IRQ mode and return to
	; executive RETI owner.
	xor	a
	ld	(_ipc_irq_active),a
	ret
; ----------------------------------------------------------------------
; Routine: ipc_irq_enter
;
; Purpose:
;   Indirect IRQ handler entry.
; Entry:
;   DE handler, HL context, prepared pages visible, IRQ masked on ISR stack.
; Exit:
;   Handler returns to trampoline continuation.
; Clobbers:
;   Handler contract; local push/RET changes no registers/flags.
; Stack:
;   Push target/RET consumes only target; no switch.
; Mapping:
;   No local DAT write; handler obeys restricted IRQ mapping contract.
; Interrupts:
;   No local DI/EI; handler must retain executive masked-IRQ policy.
; ----------------------------------------------------------------------
ipc_irq_enter:
	push	de			; the handler's entry returns to the caller
	ret

; A matching system PC is immediately before the OUT. Save the intended
; mirror byte in H and temporarily give the force-map save the old page.
; The native writers leave old A in the IRQ stub's saved AF; the copy
; writers put it in one serialized journal byte before their mirror store.
ipc_irq_pending_map:
	ld	hl,#0
	ld	a,(irq_saved_context)
	or	a
	ret	nz
	ld	hl,(irq_saved_sp)
	inc	hl
	ld	c,(hl)
	inc	hl
	ld	e,(hl)
	inc	hl
	ld	d,(hl)
	ld	hl,#ipc_irq_writer_keys
	ld	b,#(ipc_irq_writer_keys_end-ipc_irq_writer_keys)/3
ipc_irq_find_writer:
	ld	a,e
	cp	(hl)
	inc	hl
	jr	nz,ipc_irq_next_writer
	ld	a,d
	cp	(hl)
	jr	z,ipc_irq_found_writer
ipc_irq_next_writer:
	inc	hl
	inc	hl
	djnz	ipc_irq_find_writer
	ld	hl,#0
	ret
ipc_irq_found_writer:
	inc	hl
	bit	7,(hl)
	jr	z,ipc_irq_native_old
	ld	a,(copy_pending_old)
	ld	c,a
ipc_irq_native_old:
	ld	a,(hl)
	and	#7
	add	a,#<KOS_DAT_SYSTEM
	ld	l,a
	ld	h,#>KOS_DAT_SYSTEM
	ld	a,(hl)
	ld	(hl),c
	ld	h,a
	ret

	.area _RCONST
ipc_irq_writer_keys::
	.dw	sr_map_code3_out
	.db	3
	.dw	sr_map_code4_out
	.db	4
	.dw	sr_map_data5_out
	.db	5
	.dw	sr_map_data6_out
	.db	6
	.dw	copy_dst_out
	.db	0x86
	.dw	copy_src_out
	.db	0x85
	.dw	copy_restore_src_out
	.db	0x85
	.dw	copy_restore_dst_out
	.db	0x86
ipc_irq_writer_keys_end::

	.area _CODE

; Routine: _ipc_active_pages
; Return DE pointing to the serialized copy setup's snapshot of system DAT.
; AF/BC/HL volatile. Copy must consume the snapshot before another foreground
; callback can overwrite it. DAT, SP and IFF stay unchanged.
_ipc_active_pages::
	ld	hl,#KOS_DAT_SYSTEM
	ld	de,#ipc_page_snapshot
	ld	bc,#8
	ldir
	ld	de,#ipc_page_snapshot
	ret

; C definitions and layout are checked in ipc.c.
IPC_ENDPOINT_FLAGS = 4
IPC_ENDPOINT_BUSY = 7
IPC_ENDPOINT_BINDING = 8
IPC_FRAME_STATUS = 30
IPC_CALL_DEPTH = 4
IPC_REENTRANT_BIT = 0
IPC_FILE_BIT = 7
IPC_BAD_ENDPOINT = 0x02
IPC_BUSY_ENDPOINT = 0x04
IPC_FULL_DEPTH = 0x06

; int16_t ipc_call_endpoint(uint8_t number, struct kos_ipc_frame *frame)
; SDCC: A = number, DE = frame/result. IX and IFF preserved, IY caller-saved.
; Refuse absent, busy and full endpoints in that order with no frame write.
; The FILE helper owns its publication. The driver path keeps its borrowed
; frame and DEHL activation token on the caller's stable stack. The invoked
; driver preserves IX, which names the fixed endpoint row until completion.
_ipc_call_endpoint::
	push	ix
	push	de
	call	_endpoint_for
	ld	a,d
	or	e
	jp	z,ipc_call_invalid
	push	de
	pop	ix

	ld	a,IPC_ENDPOINT_BUSY(ix)
	or	a
	jr	z,ipc_call_check_depth
	bit	IPC_REENTRANT_BIT,IPC_ENDPOINT_FLAGS(ix)
	jp	z,ipc_call_busy
ipc_call_check_depth:
	ld	a,(_ipc_call_depth)
	cp	#IPC_CALL_DEPTH
	jp	nc,ipc_call_full
	bit	IPC_FILE_BIT,IPC_ENDPOINT_FLAGS(ix)
	jp	nz,ipc_call_file_route

	ld	l,IPC_ENDPOINT_BINDING(ix)
	ld	h,IPC_ENDPOINT_BINDING + 1(ix)
	call	_ipc_sr_enter
	bit	7,e
	jr	nz,ipc_call_scope_refused
	push	hl
	push	de

	ld	IPC_ENDPOINT_BUSY(ix),#1
	ld	a,(_ipc_call_depth)
	add	a,a
	ld	e,a
	ld	d,#0
	ld	hl,#_ipc_call_owner
	add	hl,de
	push	ix
	pop	de
	ld	(hl),e
	inc	hl
	ld	(hl),d
	ld	hl,#_ipc_call_depth
	inc	(hl)

	; The saved scope occupies the four bytes above the borrowed frame.
	ld	hl,#4
	add	hl,sp
	ld	e,(hl)
	inc	hl
	ld	d,(hl)
	push	ix
	pop	hl
	call	_ipc_invoke_endpoint

	; Retain the result while shared leave restores both mappings.
	ex	de,hl
	pop	de
	pop	bc
	push	hl
	push	bc
	pop	hl
	call	_ipc_sr_leave
	pop	de
	pop	bc
	ld	hl,#_ipc_call_depth
	dec	(hl)
	ld	IPC_ENDPOINT_BUSY(ix),#0
	ld	hl,#IPC_FRAME_STATUS
	add	hl,bc
	ld	(hl),e
	inc	hl
	ld	(hl),d
	pop	ix
	ret

ipc_call_file_route:
	pop	de
	push	ix
	pop	hl
	pop	ix
	jp	_ipc_call_file

ipc_call_scope_refused:
	ld	a,e
	and	#0x7f
	jr	ipc_call_refusal
ipc_call_invalid:
	ld	a,#IPC_BAD_ENDPOINT
	jr	ipc_call_refusal
ipc_call_busy:
	ld	a,#IPC_BUSY_ENDPOINT
	jr	ipc_call_refusal
ipc_call_full:
	ld	a,#IPC_FULL_DEPTH
ipc_call_refusal:
	neg
	ld	e,a
	sbc	a,a
	ld	d,a
	pop	hl
	pop	ix
	ret

ipc_asm_end::

; ---------------------------------------------------------------------------
; Fixed state.  _DATA is the fixed runtime data area, so none of it
; disappears while prepared driver CODE is open.
; ---------------------------------------------------------------------------
	.area _DATA
ipc_page_snapshot:
	.ds 8
_ipc_saved_sp::
	.ds	2

; ---------------------------------------------------------------------------
; The driver invocation stack (architecture 4.9): 512 bytes in the fixed
; core, shared by the whole driver-call chain.  ABS so no ordinary
; allocation can enter the reservation.
; ---------------------------------------------------------------------------
	.area _IPC_DRIVER_STACK (ABS)
	.org KOS_DRIVER_STACK_BASE
kos_driver_stack::
	.ds	KOS_DRIVER_STACK_SIZE
kos_driver_stack_top::
