; KonaOS Mk2 fixed IPC primitives.
; Fixed entries 1-2 remain visible while the driver domain uses entries
; 3-6. The outer call switches to the 512-byte fixed driver stack; nested
; calls reuse it. The IRQ trampoline saves/remaps/restores domain entries
; with mirror-before-OUT ordering. C owns validation, tables and policy.
; Calling conventions are SDCC sdcccall(1): 16-bit result in DE, 8-bit in A,
; first 16-bit argument in HL and second in DE.

	.module ipc_asm
	.include "hardware.inc"
	.include "memory.inc"
	.include "map_ops.inc"
	.include "kernel/runtime/fastcopy.inc"

	.globl _ipc_invoke, _ipc_invoke_here
	.globl kos_driver_stack, kos_driver_stack_top
	.globl ipc_asm_begin, ipc_asm_end
	.globl _ipc_irq_trampoline
	.globl _irq_handler_entry, _irq_handler_context, _ipc_irq_active
	.globl _kos_driver_domain

; Bank 6, the resident driver domain (architecture 2.3), and the busy
; answer of a nested span (abi/kos/errno.h KOS_EBUSY).

	.area _CODE

ipc_asm_begin::


; ---------------------------------------------------------------------------
; int16_t ipc_invoke(uint16_t entry, struct kos_ipc_frame *frame);
;   HL = entry (a window address in the resident domain),
;   DE = frame (nucleus-owned copy).
;
; The outermost call: saves the nucleus stack, switches to the fixed
; driver stack, CALLs the driver dispatch entry with HL = frame,
; restores the nucleus stack and returns the driver's result in DE.
; The domain must already be open.
;
; The two entry points keep separate return paths on purpose: an outermost
; call can be interrupted by any number of nested calls, so a shared
; "which mode am I in" cell would let the inner call decide the outer
; call's epilogue (and strand the nucleus on the driver stack once that
; stack runs out).
; ---------------------------------------------------------------------------
_ipc_invoke::
	ld	(_ipc_saved_sp),sp
	ld	sp,#kos_driver_stack_top
	call	ipc_enter		; the dispatch returns here, DE = result
	ld	sp,(_ipc_saved_sp)
	ret

; ---------------------------------------------------------------------------
; int16_t ipc_invoke_here(uint16_t entry, struct kos_ipc_frame *frame);
;
; A nested call: the driver stack is already active, so only the CALL
; happens: the dispatch entry returns straight to the caller.  Same result
; convention.  This is the same-domain fast path: the window already shows
; the target's bank, so the mapping is untouched.
; ---------------------------------------------------------------------------
_ipc_invoke_here::
ipc_enter:
	ex	de,hl			; DE = entry, HL = frame
	push	de
	ret				; enter the driver dispatch

; ---------------------------------------------------------------------------
; void ipc_irq_trampoline(void *context);     HL = the IRQ source
;
; The nucleus's handler for every driver-owned source, called by the IRQ
; dispatcher on the ISR stack with interrupts masked: the driver's handler
; for the source runs with the domain at system entries 3-6, then exactly
; what the interrupted code had there goes back (a cold set, a copy window,
; the domain itself).  The mirror is what the interrupted code has
; installed or is installing (an interrupted remap writes it before its
; OUT), so the hardware may still show the previous page in one entry: the
; domain is written whatever the mirror says, and the saved mirrors go
; back.  Each entry is written mirror first, in ascending order, as the
; span routines (dat_map.asm) do; the whole path is straight-line so that
; a tick handler fits the SIO receive FIFO's three bytes at 115,200 baud.
; Registers: IX is kept; everything else is the handler's.
; ---------------------------------------------------------------------------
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
	ld	a,#1
	ld	(_ipc_irq_active),a
	ld	hl,(KOS_DAT_SYSTEM + 5)
	push	hl			; entries 5, 6
	ld	hl,(KOS_DAT_SYSTEM + 3)
	push	hl			; entries 3, 4
	ld	hl,(_kos_driver_domain + 3)
	ld	a,l
	KOS_DAT_SET 3
	ld	a,h
	KOS_DAT_SET 4
	ld	hl,(_kos_driver_domain + 5)
	ld	a,l
	KOS_DAT_SET 5
	ld	a,h
	KOS_DAT_SET 6
	ld	h,b
	ld	l,c			; HL = the context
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
	xor	a
	ld	(_ipc_irq_active),a
	ret
ipc_irq_enter:
	push	de			; the handler's entry returns to the caller
	ret

ipc_asm_end::

; ---------------------------------------------------------------------------
; Fixed state.  _DATA is the fixed runtime data area, so none of it
; disappears while a domain is open.
; ---------------------------------------------------------------------------
	.area _DATA
_ipc_saved_sp::
	.ds	2

; ---------------------------------------------------------------------------
; The driver-domain stack (architecture 4.9): 512 bytes in the fixed
; core, shared by the whole driver-call chain.  ABS so no ordinary
; allocation can enter the reservation.
; ---------------------------------------------------------------------------
	.area _IPC_DRIVER_STACK (ABS)
	.org KOS_DRIVER_STACK_BASE
kos_driver_stack::
	.ds	KOS_DRIVER_STACK_SIZE
kos_driver_stack_top::
