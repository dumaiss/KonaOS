; -----------------------------------------------------------------------------
; KonaOS libkos: opening and closing a view, Zephyr-80 Mk2.
;
; A prepared view (xview, SYS_VIEW_PREPARE) is opened and closed through
; the far-window vector every program page zero carries (RST 28h,
; docs/abi.md section 8.3) with H = the operation and L = the view id: no
; syscall, no argument block.  The vector maps exactly the zone's pages
; and returns carry clear, or carry set with A = the error and nothing
; changed.  It clobbers AF, BC, DE and HL.
; -----------------------------------------------------------------------------

	.module kos_viewgate

	.globl _vopen
	.globl _vclose
	.globl _exe_runtime_error

	.area _CODE

; int vopen(const struct kview *v);  HL = v, the id its first byte.
; Returns DE = 0 or -errno (KOS_EBUSY, KOS_EINVAL).
_vopen::
	ld	l,(hl)
	ld	h,#0x01			; KOS_VIEW_OP_OPEN
	jr	view_op

; int vclose(const struct kview *v);  HL = v.
_vclose::
	ld	l,(hl)
	ld	h,#0x02			; KOS_VIEW_OP_CLOSE
view_op:
	rst	0x28
	jp	c,_exe_runtime_error	; A = errno -> DE = -errno
	ld	de,#0
	ret
