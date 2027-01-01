; Shared fixed CODE-only ingress for service, VFS and ROMFS policy.
	.module service_gate
	.include "hardware.inc"
	.include "memory.inc"
	.include "view_layout.inc"
	.include "view_core.inc"
	.include "bindings.inc"

	.globl kos_gate_stack, kos_gate_stack_top
	.globl sr_system_ready, sr_code_depth, sr_views
	.globl sr_cont_view, sr_data5_depth, sr_data6_depth, sr_full_reset
	.globl sr_code_admitted, sr_code_leave
	.globl _kos_service_dispatch, _kos_vfs_dispatch, _kos_romfs_dispatch
	.globl _kos_personality_switch

	.area _CODE

; Routine: _kos_service_invoke
; Entry: A=service selector, DE=validated caller-window block address
; or untouched argument for the selected body's validation. System bank,
; common syscall or boot stack. Caller page zero is installed for public
; selectors. IX/IY preserved. DE=dispatch result or a negative admission error. AF/BC/DE/HL and alternate
; sets volatile. Retains SP and IFF. Foreground only.
; Admit the live return stack and one activation before changing mapping.
; Keep the selector, block and exact predecessor on the common stack, then
; invoke the linked service and restore CODE before returning to the caller.
_kos_service_invoke::
	ex	af,af'
	xor	a
	jr	policy_admit

; Routine: _kos_vfs_invoke
; Same stack, selectors and return ABI as _kos_service_invoke. The VFS
; dispatcher receives the stable argument with the VFS CODE pair selected.
_kos_vfs_invoke::
	ex	af,af'
	ld	a,#1
	jr	policy_admit

; Routine: _kos_romfs_invoke
; Same system foreground ABI; A selects the reader operation, DE its stable
; request. Returns with the original CODE pair, SP and IFF.
_kos_romfs_invoke::
	ex	af,af'
	ld	a,#2
policy_admit:
	; Phase 1: refuse without opening a view if stack or level is unavailable.
	exx
	ld	hl,#0
	add	hl,sp
	SR_STACK_BOUNDS kos_gate_stack,kos_gate_stack_top,128,service_foreground
	jr	service_stack_ok
service_foreground:
	ld	hl,#0
	add	hl,sp
	SR_STACK_RANGE 128,service_bad_stack
service_stack_ok:
	exx
	ld	c,a
	ld	a,(sr_system_ready)
	or	a
	jr	z,service_busy
	ld	a,(sr_code_depth)
	cp	#SR_CODE_CAPACITY
	jr	nc,service_full

	; Phase 2: save the exact predecessor, then enter the single linked view.
	ex	af,af'
	push	af
	push	bc
	push	de
	ld	hl,(KOS_DAT_SYSTEM + 3)
	push	hl
	bit	1,c
	jr	nz,policy_romfs_binding
	bit	0,c
	jr	nz,policy_vfs_binding
	ld	c,#KOS_BIND_SERVICE_CODE_ID
	ld	de,(sr_views + KOS_BIND_SERVICE_CODE_ROW + KOS_VIEW_PAGES)
	jr	policy_enter
policy_vfs_binding:
	ld	c,#KOS_BIND_VFS_CODE_ID
	ld	de,(sr_views + KOS_BIND_VFS_CODE_ROW + KOS_VIEW_PAGES)
	jr	policy_enter
policy_romfs_binding:
	ld	c,#KOS_BIND_ROMFS_CODE_ID
	ld	de,(sr_views + KOS_BIND_ROMFS_CODE_ROW + KOS_VIEW_PAGES)
policy_enter:
	scf
	ex	af,af'
	call	sr_code_admitted
	pop	hl
	pop	de
	pop	bc
	pop	af
	push	hl
	bit	1,c
	jr	nz,policy_call_romfs
	bit	0,c
	jr	nz,policy_call_vfs
service_dispatch_call:
	call	_kos_service_dispatch
	jr	policy_return
policy_call_vfs:
	call	_kos_vfs_dispatch
	jr	policy_return
policy_call_romfs:
	call	_kos_romfs_dispatch

policy_return:
	; Phase 3: keep the signed result while restoring the CODE predecessor.
	exx
	pop	de
	scf
	ex	af,af'
	call	sr_code_leave
	exx
	ret
service_bad_stack:
	exx
service_busy:
	ld	a,#SR_EBUSY
	jr	service_error
service_full:
	ld	a,#SR_ENOSPC
service_error:
	neg
	ld	e,a
	ld	d,#0xFF
	ret

; Routine: _kos_service_can_abandon
; Return A=1 only when there is one CODE frame, no DATA frame and no
; continuation. System-bank personality caller; AF/HL volatile. No effects
; on stack, IFF or mapping.
_kos_service_can_abandon::
	ld	a,(sr_cont_view)
	ld	hl,#sr_data5_depth
	or	(hl)
	ld	hl,#sr_data6_depth
	or	(hl)
	jr	nz,service_retained
	ld	a,(sr_code_depth)
	cp	#1
	ret	z
service_retained:
	xor	a
	ret

; Routine: _kos_service_personality_switch
; HL=prepared takeover pages, DE=entry. Persona preflight proved one
; abandonable service scope; IFF disabled by the caller. The common stack
; owns both input words and remains visible throughout native scope reset.
; Keep the handoff words stable while retiring CODE, then tail-transfer to
; the fixed switch. No return or register preservation after takeover.
_kos_service_personality_switch::
	push	hl
	push	de
	call	sr_full_reset
	pop	de
	pop	hl
	jp	_kos_personality_switch
