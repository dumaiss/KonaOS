; Driver interrupt dispatch, the IRQ writer repair keys and the driver stack.
	.module ipc_asm
	.include "hardware.inc"
	.include "memory.inc"
	.include "map_ops.inc"

	.globl kos_driver_stack, kos_driver_stack_top
	.globl ipc_asm_begin, ipc_asm_end
	.globl _ipc_irq_trampoline
	.globl _irq_handler_entry, _irq_handler_context, _ipc_irq_active
	.globl _irq_handler_pages
	.globl irq_saved_sp,irq_saved_context,_irq_active_source
	.globl sr_map_code3_out,sr_map_code4_out,sr_map_data5_out,sr_map_data6_out
	.globl copy_dst_out,copy_src_out,copy_restore_src_out,copy_restore_dst_out
	.globl copy_pending_old

	.area _CODE

ipc_asm_begin::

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

ipc_asm_end::

; ---------------------------------------------------------------------------
; Fixed state.  _DATA is the fixed runtime data area, so none of it
; disappears while prepared driver CODE is open.
; ---------------------------------------------------------------------------
	.area _DATA
ipc_page_snapshot:
	.ds 8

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
