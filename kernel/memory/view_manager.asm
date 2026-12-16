; Bounded system manager binding. The fixed caller owns the request and
; stack. Neither the caller's CODE nor DATA6 needs to remain visible.
	.module view_manager
	.include "hardware.inc"
	.include "memory.inc"
	.include "view_layout.inc"
	.include "view_core.inc"

	.globl _kos_xmem_system_manage
	.globl sr_code_depth, sr_code_admitted, sr_code_leave
	.globl sr_data6_open, sr_data6_close
	.globl sr_system_ready, sr_manager_code_id, sr_manager_data_id
	.globl sr_manager_code_pages, sr_manager_data_page, sr_manager_data_bit
	.globl kos_gate_stack, kos_gate_stack_top

; Foreground path bound plus the overlapping IRQ and NMI entry allowance.
SR_MANAGER_STACK = 165 + 8

	.area _CODE

; Routine: _kos_xmem_system_invoke
; Entry: HL=stable complete request, foreground system bank.
; Exit: DE=signed result. SP, IX/IY and IFF preserved. AF/BC/HL and
; alternate registers are volatile. Restores all owned mapping changes.
; Stack: incoming return word already exists. Validate linked bounds before
; pushing. Caller stack and request stay fixed throughout the call.
; Interrupts: foreground only, no DI/EI, no manager recursion.
_kos_xmem_system_invoke::
	; Admit both the return word and the full request extent.
	exx
	ld	hl,#0
	add	hl,sp
	SR_STACK_RANGE SR_MANAGER_STACK,manager_gate_stack
	jr	manager_stack_ok
manager_gate_stack:
	ld	hl,#0
	add	hl,sp
	SR_STACK_BOUNDS kos_gate_stack,kos_gate_stack_top,SR_MANAGER_STACK,manager_bad_stack
manager_stack_ok:
	exx
	ld	a,h
	cp	#0x20
	jr	c,manager_invalid
	cp	#0x60
	jr	nc,manager_common_request
	cp	#0x5F
	jr	nz,manager_request_ok
	jr	manager_request_end
manager_common_request:
	cp	#>KOS_COMMON_BASE
	jr	c,manager_invalid
	cp	#0xFF
	jr	nz,manager_request_ok
manager_request_end:
	ld	a,l
	cp	#256 - SR_REQUEST_SIZE + 1
	jr	nc,manager_invalid
manager_request_ok:
	ld	a,(sr_system_ready)
	or	a
	jr	z,manager_busy
	ld	a,(sr_code_depth)
	cp	#SR_CODE_CAPACITY
	jr	nc,manager_full

	; Claim metadata first. A refusal leaves both frame stacks intact.
	push	hl
	ld	a,(KOS_DAT_SYSTEM + 6)
	push	af
	ld	a,(sr_manager_data_page)
	ld	e,a
	ld	a,(sr_manager_data_id)
	ld	c,a
	ld	a,(sr_manager_data_bit)
	ld	b,a
	call	sr_data6_open
	jr	c,manager_data_error

	; Dispatch in the prepared CODE pair using the fixed request.
	ld	hl,(KOS_DAT_SYSTEM + 3)
	push	hl
	ld	de,(sr_manager_code_pages)
	ld	a,(sr_manager_code_id)
	ld	c,a
	scf
	ex	af,af'
	call	sr_code_admitted
	ld	hl,#4
	add	hl,sp
	ld	a,(hl)
	inc	hl
	ld	h,(hl)
	ld	l,a
	call	_kos_xmem_system_manage

	; Restore CODE before DATA, with the result off the mapping registers.
	exx
	pop	de
	scf
	ex	af,af'
	call	sr_code_leave
	pop	de
	ld	e,d
	ld	a,(sr_manager_data_bit)
	ld	b,a
	call	sr_data6_close
	pop	hl
	exx
	ret

manager_data_error:
	pop	hl
	pop	hl
	jr	manager_error
manager_invalid:
	ld	a,#SR_EINVAL
	jr	manager_error
manager_full:
	ld	a,#SR_ENOSPC
	jr	manager_error
manager_bad_stack:
	exx
manager_busy:
	ld	a,#SR_EBUSY
manager_error:
	neg
	ld	e,a
	ld	d,#0xFF
	ret

	.area _DATA
sr_system_ready::
	.ds	1
sr_manager_code_id::
	.ds	1
sr_manager_code_pages::
	.ds	2
sr_manager_data_id::
	.ds	1
sr_manager_data_bit::
	.ds	1
sr_manager_data_page::
	.ds	1
sr_manager_bindings_size == . - sr_manager_code_id
