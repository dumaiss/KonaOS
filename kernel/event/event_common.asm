; KonaOS Mk2 common device-event delivery core.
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
	.globl _kos_event_post_bank
	.globl _kos_event_return_frame
	.globl _kos_event_pick
	.globl _kos_event_pick_keep
	.globl _kos_event_enter
	.globl _kos_event_unwind
	.globl _kos_event_table
	.globl _kos_event_in_handler
	.globl _kos_event_frame
	.globl _kos_event_frame_latch
	.globl _kos_event_row
	.globl _kos_event_latch
	.globl _kos_event_maybe
	.globl irq_saved_sp, irq_common_sp, irq_saved_latch
	.globl kos_gate_saved_sp, kos_gate_saved_latch, kos_gate_saved_iff
	.globl kos_gate_result_a, kos_gate_result_c, kos_gate_result_hl

; Table shape, byte for byte: kernel/event/event.h owns the C view and
; tests/test_events.py pins the two together.
EVENT_MAX   = 4                     ; KOS_EVENT_MAX
EVENT_ROW   = 12                    ; KOS_EVENT_ROW_SIZE
EVENT_SLOTS = 7                     ; KOS_EVENT_IN_HANDLER_SIZE
EVENT_OFF_BANK = 1                  ; KOS_EVENT_OFF_BANK
EVENT_OFF_PENDING = 2
EVENT_OFF_TRAMPOLINE = 6
EVENT_OFF_HANDLER = 8

; Eighteen saved register bytes, AF and PC.
EVENT_SAVED_REGS = 18
EVENT_FRAME_SIZE = 22

	.area _COMMON

; ---------------------------------------------------------------------------
; uint16_t kos_event_pick(void);
; The C view of the scan below: DE = the row to deliver, 0 = none.  The
; cold half reaches it while the window is on the nucleus, so it is the only
; entry point that may leave the C convention.
; Clobbers: AF, DE, HL, IX.
; ---------------------------------------------------------------------------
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

; ---------------------------------------------------------------------------
; void kos_event_pick_keep(void);
; The same scan for the two exit checks, which run with the caller's
; ABI-preserved registers (BC, DE, IX, IY) live and with no register to
; spare: everything is saved, and the result is read from kos_event_row.
; Clobbers: AF, HL.
; ---------------------------------------------------------------------------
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

; The scan itself.  Every syscall and interrupt exit runs it, so it ends
; at once while kos_event_maybe is clear: a post sets it, and the scan
; clears it first and sets it again for any row still holding pending
; events (a post during the scan sets it too), so nothing is lost.
; Clobbers: AF, BC, DE, HL, IX.
_kos_event_pick_core::
	ld	a,(_kos_event_latch)
	KOS_MAP_IS_PROGRAM
	jr	nz,event_pick_none
	ld	a,(_kos_event_maybe)
	or	a
	jr	z,event_pick_none
	xor	a
	ld	(_kos_event_maybe),a
	ld	a,(_kos_event_latch)
	ld	c,a
	ld	ix,#_kos_event_table
	ld	b,#EVENT_MAX
event_pick_row:
	ld	a,0(ix)			; owner: 0 marks a free row
	or	a
	jr	z,event_pick_next
	ld	a,EVENT_OFF_PENDING(ix)	; it needs pending events
	or	EVENT_OFF_PENDING+1(ix)
	jr	z,event_pick_next
	ld	a,#1			; some row still holds pending events
	ld	(_kos_event_maybe),a
	ld	a,EVENT_OFF_BANK(ix)	; the owner's bank must be the latch's
	cp	c
	jr	nz,event_pick_next
	ld	e,0(ix)			; and no handler of that process may
	ld	d,#0			; be running
	ld	hl,#_kos_event_in_handler
	add	hl,de
	ld	a,(hl)
	or	a
	jr	nz,event_pick_next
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

; ---------------------------------------------------------------------------
; void kos_event_enter(void);  never returns.
;
; Entry: kos_event_row = the row to deliver; kos_event_latch = the latch of
; the interrupted code; kos_event_frame[owner] = the frame already built.
;
; Mark the handler active, save its mapping value, restore the exact
; working context and RETI to the permanent trampoline with BC/HL/DE
; carrying handler/count/missed.
; Clobbers: everything (the frame is the application's state now).
; ---------------------------------------------------------------------------
_kos_event_enter::
	ld	ix,(_kos_event_row)
	ld	e,0(ix)
	ld	d,#0
	ld	hl,#_kos_event_in_handler
	add	hl,de
	ld	(hl),#1
	ld	hl,#_kos_event_frame_latch
	add	hl,de
	ld	a,(_kos_event_latch)	; the exact latch, for EVENT_RETURN
	ld	(hl),a
	ld	a,(_kos_event_latch)
	KOS_MAP_RESTORE
	sla	e			; the frame array is one word per process
	rl	d
	ld	hl,#_kos_event_frame
	add	hl,de
	ld	a,(hl)
	inc	hl
	ld	h,(hl)
	ld	l,a
	ld	sp,hl			; the frame memory is visible again
	ld	l,EVENT_OFF_TRAMPOLINE(ix)
	ld	h,EVENT_OFF_TRAMPOLINE+1(ix)
	push	hl			; the RETI target, below the frame
	ld	l,EVENT_OFF_PENDING(ix)
	ld	h,EVENT_OFF_PENDING+1(ix)
	ld	e,EVENT_OFF_PENDING+2(ix)
	ld	d,EVENT_OFF_PENDING+3(ix)
	xor	a
	ld	EVENT_OFF_PENDING(ix),a
	ld	EVENT_OFF_PENDING+1(ix),a
	ld	EVENT_OFF_PENDING+2(ix),a
	ld	EVENT_OFF_PENDING+3(ix),a
	ld	c,EVENT_OFF_HANDLER(ix)
	ld	b,EVENT_OFF_HANDLER+1(ix)
	ei
	reti

; ---------------------------------------------------------------------------
; void kos_event_unwind(uint16_t frame);  never returns.
;
; Entry: HL = the frame; kos_event_latch = the exact latch it was built
; under (mode, bank and page).  Restore that latch (the program stack is
; visible again), pop the frame in reverse and return to the interrupted PC
; with interrupts enabled.
; ---------------------------------------------------------------------------
_kos_event_unwind::
	ld	a,(_kos_event_latch)
	KOS_MAP_RESTORE
	ld	sp,hl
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
	ei
	ret

; ---------------------------------------------------------------------------
; uint8_t kos_event_post_bank(uint8_t in_irq);
;
; The page-zero identity of the process served by this context: the
; interrupted process for a working-context IRQ, otherwise the syscall
; caller saved by the gate.
; Clobbers: AF.
; ---------------------------------------------------------------------------
_kos_event_post_bank::
	or	a
	jr	z,event_post_bank_gate
	ld	a,(irq_saved_latch)
	KOS_MAP_IS_PROGRAM
	jr	nz,event_post_bank_gate
	ld	a,(irq_saved_latch)
	jr	event_post_bank_have
event_post_bank_gate:
	ld	a,(kos_gate_saved_latch)
event_post_bank_have:
	ld	l,a
	ret

; ---------------------------------------------------------------------------
; uint16_t kos_event_return_frame(void);
; The frame the trampoline's RST 30h left below it: kos_gate_saved_sp is the
; SP after the RST pushed its return address, so the frame is two bytes up.
; ---------------------------------------------------------------------------
_kos_event_return_frame::
	ld	hl,(kos_gate_saved_sp)
	ld	de,#2
	add	hl,de
	ex	de,hl			; sdcccall(1): a 16-bit result is in DE
	ret

; ---------------------------------------------------------------------------
; void kos_event_irq_exit(void);  returns when nothing is deliverable.
;
; Called from kernel/irq/entry.asm after the interrupted latch is back and
; while the transition stack still holds the saved registers.  The frame is
; built below the interrupted SP: the stub's [AF][PC] pair at irq_saved_sp
; completes it, and the 18 saved register bytes move under it.
; ---------------------------------------------------------------------------
_kos_event_irq_exit::
	ld	hl,(irq_saved_sp)
	ld	de,#3
	add	hl,de
	ld	a,(hl)			; the interrupted PC's high byte
	cp	#>KOS_COMMON_BASE	; application code lives below common
	ret	nc
	ld	a,(irq_saved_latch)
	ld	(_kos_event_latch),a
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
	ld	bc,#EVENT_SAVED_REGS
	ldir
	; Record the frame for its owner, then enter.
	ld	hl,(irq_saved_sp)
	ld	de,#-(EVENT_FRAME_SIZE - 4)
	add	hl,de
	push	hl
	ld	ix,(_kos_event_row)
	ld	e,0(ix)
	ld	d,#0
	sla	e
	rl	d
	ld	hl,#_kos_event_frame
	add	hl,de
	pop	de
	ld	(hl),e
	inc	hl
	ld	(hl),d
	jp	_kos_event_enter

; ---------------------------------------------------------------------------
; void kos_event_syscall_exit(void);  returns when nothing is deliverable.
;
; Called from kernel/syscall/entry.asm after the caller's latch and SP are
; restored and before the result registers are rebuilt.  The frame is built
; below the caller's RST return address and carries the syscall's result
; registers, so the handler returns into the instruction after the syscall
; with the result intact.
; ---------------------------------------------------------------------------
_kos_event_syscall_exit::
	ld	a,(kos_gate_saved_iff)
	or	a
	ret	z			; the caller had interrupts masked
	ld	hl,(kos_gate_saved_sp)
	inc	hl
	ld	a,(hl)			; the return PC's high byte
	cp	#>KOS_COMMON_BASE
	ret	nc
	ld	a,(kos_gate_saved_latch)
	ld	(_kos_event_latch),a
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
	ld	hl,#0
	add	hl,sp
	push	hl
	ld	ix,(_kos_event_row)
	ld	e,0(ix)
	ld	d,#0
	sla	e
	rl	d
	ld	hl,#_kos_event_frame
	add	hl,de
	pop	de
	ld	(hl),e
	inc	hl
	ld	(hl),d
	jp	_kos_event_enter

; ---------------------------------------------------------------------------
; State, all of it common memory: the table and the delivery state are read
; while the application's own latch is in force (the delivery) and while the
; driver's window is mapped (event_post).
; ---------------------------------------------------------------------------
	.area _COMMON_DATA
_kos_event_table::
	.ds	EVENT_MAX * EVENT_ROW
_kos_event_in_handler::
	.ds	EVENT_SLOTS
_kos_event_frame::		; one word per process slot
	.ds	EVENT_SLOTS * 2
_kos_event_frame_latch::
	.ds	EVENT_SLOTS
_kos_event_row::
	.ds	2
_kos_event_latch::
	.ds	1
_kos_event_maybe::		; 1 while some row may hold pending events
	.ds	1
