; KonaOS common device-event delivery core.
; The handler runs in the interrupted working context with its exact zones.
; SYS_EVENT_RETURN closes handler-owned views before restoring registers.
; The 22-byte program-stack frame contains HL'/DE'/BC'/AF' at +0, the main
; IY/IX/HL/DE/BC/AF set at +8, and PC at +20. The stack uses permanent pages
; outside every zone. Delivery builds below the interrupted SP.
; IRQ and syscall exits deliver only while returning to the owning process;
; otherwise they return to their gate. The trampoline returns through
; SYS_EVENT_RETURN; unwind restores the frame and leaves through EI; RET.
; Common state remains visible in working, system and driver contexts.

	.module event_common
	.include "hardware.inc"
	.include "memory.inc"
	.include "map_ops.inc"

	.globl _kos_event_irq_exit
	.globl _kos_event_syscall_exit
	.globl _kos_event_post_context
	.globl _kos_event_return_frame
	.globl _kos_event_pick
	.globl _kos_event_pick_keep
	.globl _kos_event_enter
	.globl _kos_event_unwind
	.globl _kos_event_table
	.globl _kos_event_in_handler
	.globl _kos_event_frame
	.globl _kos_event_frame_context
	.globl _kos_event_row
	.globl _kos_event_context
	.globl _kos_event_maybe, process_kind
	.globl irq_saved_sp, irq_common_sp, irq_saved_context
	.globl kos_gate_saved_sp, kos_gate_saved_context, kos_gate_saved_iff
	.globl kos_gate_result_a, kos_gate_result_c, kos_gate_result_hl

; Table shape, byte for byte: kernel/event/event.h owns the C view and
; tests/test_events.py pins the two together.
EVENT_MAX   = 4                     ; KOS_EVENT_MAX
EVENT_ROW   = 6                    ; KOS_EVENT_ROW_SIZE
	.include "view_layout.inc"
EVENT_OFF_HANDLE = 1
EVENT_OFF_PENDING = 2
	.globl kos_map_stack_top

; Eighteen saved register bytes, AF and PC.
EVENT_SAVED_REGS = 18
EVENT_FRAME_SIZE = 22

	.area _COMMON

; ----------------------------------------------------------------------
; Routine: _kos_event_pick
; Purpose:
;   C ABI wrapper for common delivery scan.
; Entry:
;   IRQs masked, kos_event_context set, common table initialized.
; Exit:
;   DE=row address or0 (sdcccall(1)); kos_event_row agrees.
; Clobbers:
;   AF, DE, HL; BC/IX/IY saved; alternate sets untouched.
; Stack:
;   Three saved register words plus scan CALL; no SP switch.
; Mapping:
;   Common scan. Successful delivery briefly maps system DATA5.
; Interrupts:
;   Caller serializes scan/post and owns DI/EI.
; ----------------------------------------------------------------------
_kos_event_pick::
	push	bc
	push	ix
	push	iy
	call	_kos_event_pick_core
	pop	iy
	pop	ix
	pop	bc
	ex	de,hl
	ret

; ----------------------------------------------------------------------
; Routine: _kos_event_pick_keep
; Purpose:
;   Scan while preserving gate ABI-live registers.
; Entry:
;   IRQs masked, kos_event_context set.
; Exit:
;   kos_event_row=deliverable row or0.
; Clobbers:
;   AF, HL; BC/DE/IX/IY preserved; alternate sets untouched.
; Stack:
;   Four saved words and scan CALL; current gate/transition stack.
; Mapping:
;   Common scan. Successful delivery briefly maps system DATA5.
; Interrupts:
;   No IFF change; called by masked IRQ/syscall exits.
; ----------------------------------------------------------------------
_kos_event_pick_keep::
	push	bc
	push	de
	push	ix
	push	iy
	call	_kos_event_pick_core
	pop	iy
	pop	ix
	pop	de
	pop	bc
	ret

; ----------------------------------------------------------------------
; Routine: _kos_event_pick_core
; Purpose:
;   Select lowest deliverable pending row and rebuild advisory hint.
; Entry:
;   kos_event_context describes target return context, IRQs masked; valid live
;   owner pids.
; Exit:
;   HL and kos_event_row=row or0; hint set if examined row has pending,
;   cleared/rebuilt on full scan.
; Clobbers:
;   AF, BC, DE, HL, IX; IY/alternate sets untouched.
; Stack:
;   One local PUSH IX/POP HL on success; no SP switch.
; Mapping:
;   Common scan. Read the selected binding via system DATA5, restoring DAT and SP.
; Interrupts:
;   No DI/EI; callers mask IRQs, no nested handler delivery.
; Implementation walkthrough:
;   1. Return without scanning for system context or already-zero hint.
;   2. Otherwise clear hint,
;   visit live rows with pending, set hint before testing identity/handler
;   flag. 3. Publish first matching row or zero after exhaustion. Early
;   success leaves hint set for later draining. Commit one delivery epoch
;   before the caller enters the selected callback.
; ----------------------------------------------------------------------
_kos_event_pick_core::
	; Phase 1: return for system context or zero hint; otherwise clear/rebuild.
	ld	a,(_kos_event_context)
	KOS_MAP_IS_PROGRAM
	jp	nz,event_pick_none
	ld	a,(_kos_event_maybe)
	or	a
	jp	z,event_pick_none
	xor	a
	ld	(_kos_event_maybe),a
	ld	a,(_kos_event_owner)
	ld	c,a
	ld	ix,#_kos_event_table
	ld	b,#EVENT_MAX
	; Phase 2: rebuild hint for pending rows before matching identity/nonnesting.
event_pick_row:
	ld	a,0(ix)			; owner: 0 marks a free row
	or	a
	jr	z,event_pick_next
	ld	a,EVENT_OFF_PENDING(ix)	; it needs pending events
	or	EVENT_OFF_PENDING+1(ix)
	jr	z,event_pick_next
	ld	a,#1			; some row still holds pending events
	ld	(_kos_event_maybe),a
	ld	a,0(ix)
	cp	c
	jr	nz,event_pick_next
	ld	a,(_kos_event_in_handler)
	or	a
	jr	nz,event_pick_next
	; Phase 3: read just the two code words. The caller may still have
	; a working SP. Use the free mapper stack only as NMI headroom,
	; with no calls or pushes, restoring the exact bank before SP.
	ld	a,#EVENT_MAX
	sub	b
	add	a,a
	ld	e,a
	add	a,a
	add	a,e
	add	a,#PROC_BINDINGS
	ld	l,a
	ld	a,c
	add	a,#0x9f
	ld	h,a
	ld	(event_pick_sp),sp
	ld	sp,#kos_map_stack_top
	ld	a,(KOS_DAT_CONTROL)
	ld	d,a
	KOS_MAP_SYSTEM
	ld	e,(hl)
	inc	hl
	ld	a,(hl)
	ld	(event_code+1),a
	inc	hl
	ld	a,(hl)
	ld	(event_code+2),a
	inc	hl
	ld	a,(hl)
	ld	(event_code+3),a
	ld	a,e
	ld	(event_code),a
	; Every successful pick commits to one callback. Advance its durable
	; epoch in the same masked process mapping before pending is drained.
	ld	l,#PROC_DELIVERIES
	inc	(hl)
	jr	nz,event_picked
	inc	l
	inc	(hl)
	jr	nz,event_picked
	inc	l
	inc	(hl)
	jr	nz,event_picked
	inc	l
	inc	(hl)
event_picked:
	ld	a,d
	KOS_DAT_SELECT
	ld	sp,(event_pick_sp)
	push	ix
	pop	hl
	ld	(_kos_event_row),hl
	ret
event_pick_next:
	ld	de,#EVENT_ROW
	add	ix,de
	djnz	event_pick_row
event_pick_none:
	ld	hl,#0
	ld	(_kos_event_row),hl
	ret

; ----------------------------------------------------------------------
; Routine: _kos_event_enter
; Purpose:
;   Commit delivery and transfer to process trampoline.
; Entry:
;   Selected kos_event_row, kos_event_context and owner frame valid, IRQs
;   masked.
; Exit:
;   Handler active, counters cleared; BC=handler,HL=pending,DE=missed,
;   EI/RET to trampoline, using RETI only on an unacknowledged IRQ.
; Clobbers:
;   Main AF/BC/DE/HL/IX/SP internally; interrupted state belongs to frame;
;   IY/alternate sets not directly modified.
; Stack:
;   Restore mapping before moving SP to owner frame; push trampoline
;   immediately below frame for the return instruction.
; Mapping:
;   Common code/row visible, working image and permanent frame pages
;   restored before stack access.
; Interrupts:
;   Caller masks; EI directly precedes the return, so the handler runs enabled.
; Implementation walkthrough:
;   1. Mark the running handler active and save its page zero. 2. Restore
;   target mapping before frame SP. 3. Push trampoline, snapshot/drain both
;   counters and load the handler pointer before returning enabled. Frame survives below handler
;   stack until EVENT_RETURN; no validation or local unwind.
; ----------------------------------------------------------------------
_kos_event_enter::
	; Gates and EVENT_RETURN are software returns with no IRQ to acknowledge.
	ld	a,#1
event_enter_kind:
	ld	b,a
	; Phase 1: mark handler active and retain mapping identity per owner.
	ld	ix,(_kos_event_row)
	ld	a,#1
	ld	(_kos_event_in_handler),a
	ld	a,(_kos_event_context)
	ld	(_kos_event_frame_context),a
	; Phase 2: restore frame visibility before switching SP.
	KOS_MAP_RESTORE
	ld	sp,(_kos_event_frame)
	ld	hl,(event_code)
	push	hl
	; Phase 3: snapshot counters before the enabled return.
	ld	l,EVENT_OFF_PENDING(ix)
	ld	h,EVENT_OFF_PENDING+1(ix)
	ld	e,EVENT_OFF_PENDING+2(ix)
	ld	d,EVENT_OFF_PENDING+3(ix)
	xor	a
	ld	EVENT_OFF_PENDING(ix),a
	ld	EVENT_OFF_PENDING+1(ix),a
	ld	EVENT_OFF_PENDING+2(ix),a
	ld	EVENT_OFF_PENDING+3(ix),a
	; An acknowledged or software resume already completed the IRQ
	; bridge. Use plain RET there, exactly one RETI for a hardware IRQ.
	dec	b
	ld	bc,(event_code+2)
	jr	z,event_acked
	ei
	reti
event_acked:
	ei
	ret

; ----------------------------------------------------------------------
; Routine: _kos_event_unwind
; Purpose:
;   Consume saved delivery frame and resume interrupted program.
; Entry:
;   HL=valid 22-byte frame, kos_event_context set, IRQs masked.
; Exit:
;   Primary/alternate register sets restored, PC consumed, IRQs enabled.
; Clobbers:
;   Frame supplies all restored registers; no separate register-preservation
;   promise.
; Stack:
;   Mapping restored before SP=frame; pop alternate then primary words and
;   RET consumes PC.
; Mapping:
;   Common code survives; frame permanent process pages visible in restored
;   working context.
; Interrupts:
;   EI immediately before RET; NMI may arrive at any boundary and never
;   remaps.
; Implementation walkthrough:
;   1. Restore working mapping and select frame stack. 2. Pop HL/DE/BC
;   alternate and AF alternate, then main IY/IX/HL/DE/BC/AF. 3. EI/RET
;   consumes interrupted PC. No frame validation, disabled-IFF preservation
;   or cleanup beyond frame consumption.
; ----------------------------------------------------------------------
_kos_event_unwind::
	; Phase 1: mapping must precede frame SP.
	ld	a,(_kos_event_context)
	KOS_MAP_RESTORE
	ld	sp,hl
	; Phase 2: consume saved alternate set before primary register words.
	exx
	pop	hl			; HL'
	pop	de			; DE'
	pop	bc			; BC'
	exx
	ex	af,af'
	pop	af			; AF'
	ex	af,af'
	pop	iy
	pop	ix
	pop	hl
	pop	de
	pop	bc
	pop	af
	; Phase 3: restore enabled execution only after full frame is consumed.
	ei
	ret

; ----------------------------------------------------------------------
; Routine: _kos_event_post_context
; Purpose:
;   Resolve served process identity for driver posting.
; Entry:
;   A=in_irq, ignored. IRQ and gate paths share the running owner.
; Exit:
;   A=L=slot plus one, zero when detached.
; Clobbers:
;   A and L only. The current stack, mapping, IFF and flags are unchanged.
;   The common owner remains readable with a provider's DATA windows live.
; ----------------------------------------------------------------------
_kos_event_post_context::
	; Kernel gates retain their running owner. Detached/idle uses zero.
	ld	a,(_kos_event_owner)
	ld	l,a
	ret

; ----------------------------------------------------------------------
; Routine: _kos_event_return_frame
; Purpose:
;   Resolve trampoline frame above its syscall RST return.
; Entry:
;   Active gate saved SP points to RST return PC.
; Exit:
;   DE=kos_gate_saved_sp+2 (sdcccall(1)).
; Clobbers:
;   F, DE, HL; A/BC/IX/IY and alternate sets untouched.
; Stack:
;   Reads saved SP, no SP switch.
; Mapping:
;   Common saved state; pointer returned without frame dereference.
; Interrupts:
;   No IFF change; caller validates delivery state.
; ----------------------------------------------------------------------
_kos_event_return_frame::
	ld	hl,(kos_gate_saved_sp)
	ld	de,#2
	add	hl,de
	ex	de,hl			; sdcccall(1): a 16-bit result is in DE
	ret

; ----------------------------------------------------------------------
; Routine: _kos_event_irq_exit
; Purpose:
;   Build event frame from IRQ transition saves before program return.
; Entry:
;   Restored interrupted mapping, IRQs masked; irq_saved_sp holds AF/PC and
;   irq_common_sp register block.
; Exit:
;   When no event is deliverable, returns; otherwise transfers through
;   _kos_event_enter.
; Clobbers:
;   AF, DE, HL on no-delivery path, BC/IX on transfer; gate restores frame-
;   owned registers. Alternate sets untouched locally.
; Stack:
;   Copy18 register bytes below foreground AF/PC creates22-byte frame;
;   current transition stack retained until enter.
; Mapping:
;   Common code/state and foreground permanent stack visible; reject PC high
;   byte at/above common.
; Interrupts:
;   Masked throughout frame construction, enter owns the enabled return.
; Implementation walkthrough:
;   1. Reject nonapplication return PC and scan against saved mapping. 2.
;   Copy transition register block below foreground AF/PC. 3. Publish frame
;   pointer for selected owner then JP enter; no-delivery keeps transition
;   frame for ordinary IRQ cleanup.
; ----------------------------------------------------------------------
_kos_event_irq_exit::
	; Phase 1: accept only application PC and a selected deliverable row.
	ld	hl,(irq_saved_sp)
	ld	de,#3
	add	hl,de
	ld	a,(hl)			; the interrupted PC's high byte
	cp	#>KOS_COMMON_BASE	; application code lives below common
	ret	nc
	ld	a,(irq_saved_context)
	ld	(_kos_event_context),a
	call	_kos_event_pick_keep
	ld	hl,(_kos_event_row)
	ld	a,h
	or	l
	ret	z
	; Build the frame below the interrupted stack.
	ld	hl,(irq_saved_sp)
	ld	de,#-(EVENT_FRAME_SIZE - 4)
	add	hl,de			; HL = the frame
	ex	de,hl
	ld	hl,(irq_common_sp)	; the saved registers, HL' first
	; Phase 2: copy saved eighteen bytes below existing AF/PC pair.
	ld	bc,#EVENT_SAVED_REGS
	ldir
	; Record the frame for its owner, then enter.
	ld	hl,(irq_saved_sp)
	ld	de,#-(EVENT_FRAME_SIZE - 4)
	add	hl,de
	; Phase 3: publish process-owned frame before nonreturning enter.
	ld	(_kos_event_frame),hl
	ld	a,(process_kind)
	jp	event_enter_kind

; ----------------------------------------------------------------------
; Routine: _kos_event_syscall_exit
; Purpose:
;   Build delivery frame carrying syscall results.
; Entry:
;   Caller mapping/SP restored, IRQs masked, saved IFF/result globals valid,
;   preserved ABI registers live.
; Exit:
;   No-delivery returns to gate; delivery never returns and transfers to
;   trampoline.
; Clobbers:
;   AF, HL on no-delivery path; transfer saves main/alternate registers into
;   frame and uses BC/DE/IX as scratch.
; Stack:
;   Remove this helper CALL return so RST PC is frame top, push
;   result/register words below it, publish SP.
; Mapping:
;   Common code/state, permanent program stack pages visible, return PC
;   below common.
; Interrupts:
;   Disabled original IFF refuses delivery; enabled path still masked until
;   enter via EI/RET.
; Implementation walkthrough:
;   1. Require saved enabled IFF and application PC, then scan. 2. Discard
;   helper return and push syscall AF/HL plus ABI/alternate state below RST
;   PC. 3. Publish owner frame and JP enter. No delivery leaves helper CALL
;   frame for RET; no duplicated result publication.
; ----------------------------------------------------------------------
_kos_event_syscall_exit::
	; Phase 1: require enabled application return and deliverable row.
	ld	a,(kos_gate_saved_iff)
	or	a
	ret	z			; the caller had interrupts masked
	ld	hl,(kos_gate_saved_sp)
	inc	hl
	ld	a,(hl)			; the return PC's high byte
	cp	#>KOS_COMMON_BASE
	ret	nc
	ld	a,(kos_gate_saved_context)
	ld	(_kos_event_context),a
	call	_kos_event_pick_keep
	ld	hl,(_kos_event_row)
	ld	a,h
	or	l
	ret	z
	; Build the frame by pushing downward from the caller's SP; the RST
	; return address is already at the top of it (the frame's PC).  This
	; call's own return address goes first, so that the RST return
	; address is exactly the frame's PC and the unwind leaves SP at the
	; caller's SP (as the IRQ path does).  Offsets are relative to the 22-byte frame.
	; Phase 2: discard helper return so RST PC caps reconstructed result frame.
	pop	hl
	ld	a,(kos_gate_result_c)
	rra				; the result flag -> carry
	ld	a,(kos_gate_result_a)
	push	af			; +18: AF, as the syscall returns it
	push	bc			; +16
	push	de			; +14
	ld	hl,(kos_gate_result_hl)
	push	hl			; +12: the primary result
	push	ix			; +10
	push	iy			; +8
	ex	af,af'
	push	af			; +6: AF', unspecified across a syscall
	ex	af,af'
	exx
	push	bc			; +4
	push	de			; +2
	push	hl			; +0
	exx
	; Record the frame for its owner: SP is the frame.
	; Phase 3: publish frame SP for selected owner before enter.
	ld	hl,#0
	add	hl,sp
	ld	(_kos_event_frame),hl
	jp	_kos_event_enter

; ---------------------------------------------------------------------------
; State, all of it common memory: the table and the delivery state are read
; while the application's own latch is in force (the delivery) and while the
; driver's window is mapped (event_post).
; ---------------------------------------------------------------------------
	.area _COMMON_DATA
_kos_event_table::
	.ds	EVENT_MAX * EVENT_ROW
_kos_event_in_handler::	.ds	1
_kos_event_frame::	.ds	2
_kos_event_frame_context::	.ds	1
_kos_event_owner::	.ds	1
event_code:	.ds	4
event_pick_sp:	.ds	2
_kos_event_row::
	.ds	2
_kos_event_context::
	.ds	1
_kos_event_maybe::		; 1 while some row may hold pending events
	.ds	1
