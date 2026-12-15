; Test-only combined invocation using the ordinary prepared IPC leaves.
	.module p3_c4
	.globl _ipc_sr_enter,_ipc_sr_leave,_ipc_invoke,_ipc_invoke_here
	.globl sr_code_enter,sr_code_leave
	.globl p3_c4_code_prior,p3_c4_code_pages,p3_c4_code_id

	.area _P3_C4_TEST
; HL=linked SIO binding. Match the reference call/leaf/return boundary.
p3_c4_combined::
	call combined_call
p3_c4_stop::
	halt
combined_call:
	call _ipc_sr_enter
	ret c
	push hl
	push de
	ld de,(p3_c4_payload)
	ld hl,#p3_c4_leaf
	ld a,(p3_c4_nested)
	or a
	jr nz,combined_nested
	call _ipc_invoke
	jr combined_return
combined_nested:
	call _ipc_invoke_here
combined_return:
	pop de
	pop hl
	jp _ipc_sr_leave
p3_c4_value::
	.db 0
p3_c4_payload:
	.dw 0xA000
p3_c4_nested:
	.db 0

; Match the earlier equivalent CODE boundary on the currently linked core.
p3_c4_code_only::
	ld hl,(p3_c4_code_payload)
	call p3_c4_code_call
p3_c4_code_stop::
	halt
p3_c4_code_call:
	exx
	ld hl,(p3_c4_code_prior)
	push hl
	ld de,(p3_c4_code_pages)
	ld c,#p3_c4_code_id
	scf
	ex af,af'
	call sr_code_enter
	jr c,p3_c4_code_error
	exx
	call p3_c4_leaf
	exx
	pop de
	scf
	ex af,af'
	call sr_code_leave
	exx
	ret
p3_c4_code_error:
	pop de
	exx
	ret
p3_c4_code_payload:
	.dw 0x8000

	.area _P3_C4_LEAF
; The baseline comparison's one read and one write, in actual mapped CODE.
p3_c4_leaf::
	ld a,(hl)
	ld (p3_c4_value),a
	ret
