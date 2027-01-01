; -----------------------------------------------------------------------------
; Channel-call self-test image (test-only; tests/test_ipc_channel_sim.py).
;
; The kernel's channel call (kernel/ipc/ipc_call.asm), its gates
; (kernel/syscall/entry.asm, page_zero.asm), the comparing writers
; (kernel/memory/view_static.asm), the DAT state (mapping.asm), the IRQ
; executive and trampoline with its writer keys (kernel/irq/*.asm,
; kernel/ipc/ipc_asm.asm) and the event core, linked around this file:
; stubs for the C symbols those sources name, a "process" that issues
; RST 20h, test providers in two CODE pairs, an IRQ handler and an NMI
; owner.  The test loads the linked image into SRAM, writes the channel
; and endpoint rows (standing in for bind), sets registers and runs.
;
; Link pages (address >> 13) and the physical pages the test loads them in:
;
;   00h  80h  system page zero (vectors 0020h, 0030h, NMI 0066h)
;   01h  81h  fixed code              02h  82h  fixed data, driver/ISR stacks
;   07h  FFh  common
;   0Bh  BEh  provider pair A, 6000h  0Ch  BFh  (pair A, 8000h)
;   13h  BCh  provider pair B, 6000h  14h  BDh  (pair B, 8000h)
;   1Bh  93h  the process's code, working entry 11 (6000h)
;
; Provider DATA: B6h (window 5, A000h) and B7h (window 6, C000h).  The
; process: page zero 90h, stack in 92h (working entry 10), buffers in 95h
; (A000h).
; -----------------------------------------------------------------------------

	.module	ipc_channel_test
	.include "hardware.inc"
	.include "memory.inc"
	.include "irq.inc"
	.include "kernel/ipc/ipc_call.inc"

	.globl	kos_copy_in, kos_copy_out, kos_ipc_peer, kos_ipc_nucleus
	.globl	_ipc_irq_trampoline, _irq_active_source
	.globl	kos_system_stack_bottom, kos_system_stack_top
kos_system_stack_bottom = KOS_IRQ_STACK_TOP
kos_system_stack_top = KOS_STACK_INIT_SP

; Endpoint numbers the providers call (the test writes the same rows).
EP_JOY		= 1
EP_SND		= 2
EP_SELF		= 5
EP_DEEP		= 6
EP_FORGE	= 9

PROVIDER_DATA	= 0xBE00	; window 5 (B6h): copy destination / source

	.area	_CODE
	.area	_DATA
	.area	_COMMON
	.area	_COMMON_DATA

; ---- system page zero: the NMI entry ---------------------------------------

	.area	_CHANNEL_TEST_LOW (ABS)
	.org	KOS_NMI_ENTRY
	jp	KOS_RT_VECTOR

; ---- the process (working entry 11, 6000h) --------------------------------

	.area	_PROC
p_call::
	rst	0x20
p_done::
	jr	p_done

; ---- fixed: the C symbols the linked sources name ---------------------------

	.area	_CODE

; The IRQ executive's dispatcher (kernel/irq/irq.c's role for a claimed
; source): the trampoline, with the source as its context.
_irq_dispatch::
	ld	a,(_irq_active_source)
	ld	l,a
	ld	h,#0
	jp	_ipc_irq_trampoline

; Paths the self-test never takes.  Reaching one stops the test.
_kernel_syscall_dispatch::
sr_dynamic_data_retire::
sr_cont_view::
_panic::
_early_console_init::
_ipc_bulk_unmap::	; the fixture never opens a font span
process_switch::
ct_trap::
	halt
	jr	ct_trap

; A nucleus body calling kos_ipc_peer / kos_ipc_nucleus on the gate stack.
ct_peer::
	call	kos_ipc_peer
ct_peer_done::
	jr	ct_peer_done
ct_nucleus::
	call	kos_ipc_nucleus
ct_nucleus_done::
	jr	ct_nucleus_done

	.area	_DATA
_kos_view_page::	.ds 1
_process_running_pid::	.ds	1
_ipc_irq_active::	.ds	1
_ipc_bulk_owner::	.ds	1	; no live font span in this fixture
_irq_handler_entry::	.ds	2 * 8
_irq_handler_context::	.ds	2 * 8
_irq_handler_pages::	.ds	4 * 8
_kos_syscall_number::	.ds	1
_kos_syscall_args::	.ds	2
_kos_syscall_result_a::	.ds	1
_kos_syscall_result_c::	.ds	1
_kos_syscall_result_hl::	.ds	2
sr_views::		.ds	16
ct_slot_image::		.ds	IPC_SLOT_IMAGE	; kos_ipc_nucleus's prepared slot

; ---- common: return target, NMI owner, counters --------------------------

	.area	_COMMON
ct_stop::
	jr	ct_stop

; The RT owner's NMI handler: two bytes of stack, no mapping change.
ct_rt_tick::
	push	hl
	ld	hl,(ct_nmi_count)
	inc	hl
	ld	(ct_nmi_count),hl
	pop	hl
	retn

	.area	_COMMON_DATA
kos_proc_page0::	.ds	1
	.ds	32
kos_map_stack_top::
ct_nmi_count::	.ds	2
ct_irq_count::	.ds	2
ct_irq_data::	.ds	1	; the handler's read of its DATA5 page
ct_saved_sp::	.ds	2	; prov_snd's own SP across the stack-in-window copy
ct_irq_copy::	.ds	1	; errno of the handler's kos_copy_in
ct_irq_peer::	.ds	1	; errno of the handler's kos_ipc_peer

	.area	_CHANNEL_TEST_RT (ABS)
	.org	KOS_RT_VECTOR
	jp	ct_rt_tick

; ---- provider pair A (6000h) --------------------------------------------------

	.area	_PROV_A

; JOY read: B = op 0, C = pad.  HL = latch byte or -EINVAL; DE = the caller
; identity it was given (checked by the test).
prov_joy::
	ld	e,a
	ld	d,#0
	ld	a,b
	or	a
	jr	nz,pj_bad
	ld	a,c
	cp	#2
	jr	nc,pj_bad
	ld	c,#KOS_JOY0_PORT
	or	a
	jr	z,pj_in
	ld	c,#KOS_JOY1_PORT
pj_in:
	in	a,(c)
	ld	l,a
	ld	h,#0
	ret
pj_bad:
	ld	hl,#-IPC_EINVAL
	ret

; Copy the whole IN buffer to PROVIDER_DATA.  HL = bytes or -errno.  Op
; PS_STACK_OP runs the same copy on a stack at D000h, inside window 6, the
; window a copy to PROVIDER_DATA borrows: the copy must refuse (EINVAL).
PS_STACK_OP	= 0x55
prov_snd::
	ld	a,b			; the op
	sub	#PS_STACK_OP
	push	af			; Z: the stack-in-window variant
	push	iy
	pop	bc
	ld	a,b
	and	#IPC_BUF_LENGTH_HIGH_MASK
	ld	b,a
	ld	hl,#PROVIDER_DATA
	ld	de,#0
	pop	af
	jr	z,ps_stack
	call	kos_copy_in
	ret	nc
	jp	prov_errno
ps_stack:
	ld	(ct_saved_sp),sp
	ld	sp,#0xD000
	call	kos_copy_in
	ld	sp,(ct_saved_sp)	; flags kept
	ret	nc
	jp	prov_errno

; Fill the whole OUT buffer from PROVIDER_DATA.  HL = bytes or -errno.
prov_fill::
	push	iy
	pop	bc
	ld	a,b
	and	#IPC_BUF_LENGTH_HIGH_MASK
	ld	b,a
	ld	hl,#PROVIDER_DATA
	ld	de,#0
	call	kos_copy_out
	ret	nc
	jp	prov_errno

; Same-group nested call: JOY pad 0.  HL = JOY's result, DE its identity.
prov_nest_s::
	push	iy
	ld	a,#EP_JOY
	ld	bc,#0
	ld	iy,#0
	call	kos_ipc_peer
	pop	iy
	ret	nc
	jp	prov_errno

; A non-reentrant endpoint calling itself: the inner call is refused, so
; HL = -EBUSY (1234h would mean it ran).
prov_self::
	ld	a,b
	or	a
	jr	nz,ps_inner
	push	iy
	ld	a,#EP_SELF
	ld	b,#1
	ld	iy,#0
	call	kos_ipc_peer
	pop	iy
	ret	nc
	jp	prov_errno
ps_inner:
	ld	hl,#0x1234
	ret

; Reentrant recursion: DE = levels still to call.  HL = the deepest result.
prov_deep::
	ld	a,d
	or	e
	jr	z,pd_leaf
	dec	de
	push	iy
	ld	a,#EP_DEEP
	ld	iy,#0
	call	kos_ipc_peer
	pop	iy
	ret	nc
	jp	prov_errno
pd_leaf:
	ld	hl,#0
	ret

; Outer half of the forged-token case: holds the user's buffer (request 0)
; and calls the forger, with no buffer, as request 1.
prov_forge_outer::
	push	iy
	ld	a,#EP_FORGE
	ld	iy,#0
	call	kos_ipc_peer
	pop	iy
	ret	nc
	jp	prov_errno

; The forger: copy 8 bytes with the outer provider's token (request 0, a
; live request of another endpoint), then with request 2 (not live).
; HL and DE = the two results (-errno, or the byte count if accepted).
prov_forge::
	push	ix
	ld	ix,#0
	ld	hl,#PROVIDER_DATA
	ld	de,#0
	ld	bc,#8
	call	kos_copy_in
	call	c,prov_errno
	push	hl
	ld	ix,#2 << IPC_TOKEN_SHIFT
	ld	hl,#PROVIDER_DATA
	ld	de,#0
	ld	bc,#8
	call	kos_copy_in
	call	c,prov_errno
	ex	de,hl
	pop	hl
	pop	ix
	ret

; The IRQ handler (claimed source CTC2): counts and reads its DATA5 page,
; then tries a copy and a peer call, both of which the channel core must
; refuse with EBUSY before touching any shared cell.  ct_irq_copy and
; ct_irq_peer keep the errno each returned (FFh: the call was accepted).
ct_irq_handler::
	ld	hl,(ct_irq_count)
	inc	hl
	ld	(ct_irq_count),hl
	ld	a,(PROVIDER_DATA)
	ld	(ct_irq_data),a
	ld	hl,#PROVIDER_DATA
	ld	de,#0
	ld	bc,#1
	call	kos_copy_in
	jr	c,cih_copy
	ld	a,#0xFF
cih_copy:
	ld	(ct_irq_copy),a
	push	iy
	ld	a,#EP_JOY
	ld	bc,#0
	ld	iy,#0
	call	kos_ipc_peer
	pop	iy
	jr	c,cih_peer
	ld	a,#0xFF
cih_peer:
	ld	(ct_irq_peer),a
	ret

; A = errno -> HL = -errno.
prov_errno:
	neg
	ld	l,a
	ld	h,#0xFF
	ret

; ---- provider pair B (6000h) --------------------------------------------------

	.area	_PROV_B

; Cross-group nested call into JOY pad 0.
prov_nest_x::
	push	iy
	ld	a,#EP_JOY
	ld	bc,#0
	ld	iy,#0
	call	kos_ipc_peer
	pop	iy
	ret	nc
	jr	px_errno

; Forward the whole IN buffer to the sound provider, named by this
; request's token.
prov_fwd::
	push	iy
	push	iy
	pop	hl
	ld	a,h
	and	#IPC_BUF_LENGTH_HIGH_MASK
	or	#(IPC_DIR_IN << 6) | (1 << IPC_BUF_FORWARD_BIT)
	ld	h,a
	push	hl
	pop	iy			; IX = own token + offset 0
	ld	a,#EP_SND
	ld	bc,#0
	call	kos_ipc_peer
	pop	iy
	ret	nc
px_errno:
	neg
	ld	l,a
	ld	h,#0xFF
	ret
