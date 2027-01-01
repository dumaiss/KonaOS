; Native validating entry for mutable/prepared system descriptors.
; No operation switches banks or enters the application RST path. The
; caller supplies the foreground system scope and a stable stack.
	.module view_dynamic
	.include "view_layout.inc"
	.include "view_core.inc"

	.globl sr_dynamic, sr_dynamic_handler, sr_dynamic_data_retire
	.globl sr_view_lookup, sr_invalid, sr_busy
	.globl sr_code_depth, sr_code_top, sr_code_frames
	.globl sr_data5_top, sr_data6_top, sr_data5_frames, sr_data6_frames
	.globl sr_data5_depth, sr_data6_depth
	.globl sr_code_enter, sr_code_leave, sr_map_code
	.globl sr_data5_open, sr_data6_open, sr_data5_close_resident, sr_data6_close_resident
	.globl sr_previous_code, sr_previous_data5, sr_previous_data6
	.globl sr_map_data5, sr_map_data6
	.globl sr_partial_unwind_owned, sr_views
	.globl sr_capture, sr_settle, sr_cont_view, sr_cont_serial
	.globl _kos_system_views, sr_system_ready
	.globl sr_cont_keep, sr_dynamic_state, sr_dynamic_end

	.area _CODE

; H=OPEN/CLOSE/ENTER/LEAVE/REPLACE, L=view ID or cookie, E=replaced view ID.
; Routine: sr_dynamic
; H=operation, L=view ID/cookie, E=replace predecessor. A=result/error
; with carry for refusal. AF/BC/DE/HL and AF' volatile. Preserve SP/IFF.
; Check linked stack, readiness and ownership before publishing the top.
; Only the serialized foreground system bank may call; fixed scratch holds
; the validated row until its predecessor and mirrors are settled.
sr_dynamic::
	exx
	ld	hl,#0
	add	hl,sp
	SR_STACK_RANGE 32,sr_dynamic_stack
	exx
	ld	a,(sr_system_ready)
	or	a
	jp	z,sr_busy
	ld	a,e
	ld	(sr_old),a
	ld	a,l
	ld	(sr_id),a
	ld	a,h
	ld	(sr_op),a
	cp	#4
	jp	z,sr_dynamic_leave
	cp	#1
	jp	c,sr_invalid
	cp	#6
	jp	nc,sr_invalid
	ld	a,l
	call	sr_validate_row
	ret	c
	ld	(sr_row),hl
	ld	a,(sr_op)
	cp	#3
	jp	z,sr_dynamic_enter
	call	sr_validate_data
	ret	c
	ld	a,(sr_op)
	cp	#2
	jp	z,sr_dynamic_close
	ld	hl,(sr_row)
	bit	7,(hl)
	jp	nz,sr_busy
	ld	a,(sr_op)
	cp	#5
	jp	z,sr_dynamic_replace

; Capture the actual current top, not a predecessor frozen into a binding.
	ld	hl,(sr_top)
	ld	a,(hl)
	ld	(sr_below),a
	call	sr_dynamic_page
	ld	a,(sr_id)
	ld	c,a
	ld	b,#0
	ld	a,(sr_zone)
	cp	#2
	jr	nz,1$
	call	sr_data5_open
	jr	2$
1$:
	call	sr_data6_open
2$:
	ret	c
	jp	sr_publish_open

sr_dynamic_stack:
	exx
	jp	sr_busy

sr_validate_row:
	cp	#SR_PINNED_MAX * 8
	jp	c,sr_invalid
	cp	#SR_VIEW_MAX * 8
	jp	nc,sr_invalid
	ld	c,a
	and	#SR_GEN_MASK
	jp	z,sr_invalid
	push	bc
	ld	a,c
	call	sr_view_lookup
	pop	bc
	ld	a,(hl)
	xor	c
	and	#SR_GEN_MASK
	jp	nz,sr_invalid
	inc	hl
	ld	a,(hl)
	dec	hl
	cp	#SR_OWNER
	jp	nz,sr_invalid
	or	a
	ret

sr_validate_data:
	bit	3,(hl)
	jp	nz,sr_invalid
	push	hl
	inc	hl
	inc	hl
	ld	a,(hl)
	ld	(sr_zone),a
	ld	de,#sr_data5_top
	cp	#2
	jr	z,3$
	ld	de,#sr_data6_top
	cp	#3
	jr	nz,sr_bad_data
3$:
	ld	(sr_top),de
	add	a,#3
	inc	hl
	inc	hl
	inc	hl
	cp	(hl)
	jr	nz,sr_bad_data
	inc	hl
	ld	a,(hl)
	cp	#1
	jr	nz,sr_bad_data
	pop	hl
	or	a
	ret
sr_bad_data:
	pop	hl
	jp	sr_invalid

sr_dynamic_enter:
	ld	a,(sr_dynamic_handler)
	or	a
	jp	nz,sr_busy
	ld	a,(hl)
	and	#SR_OPEN | SR_CODE
	cp	#SR_OPEN | SR_CODE
	jp	nz,sr_invalid
	inc	hl
	inc	hl
	ld	a,(hl)
	cp	#1
	jp	nz,sr_invalid
	inc	hl
	inc	hl
	inc	hl
	ld	a,(hl)
	cp	#3
	jp	nz,sr_invalid
	inc	hl
	ld	a,(hl)
	cp	#2
	jp	nz,sr_invalid
	inc	hl
	ld	e,(hl)
	inc	hl
	ld	d,(hl)
	ld	a,(sr_id)
	ld	c,a
	scf
	ex	af,af'
	call	sr_code_enter
	ret	c
	ld	a,(sr_code_top)
	or	a
	ret

sr_dynamic_leave:
	ld	a,(sr_dynamic_handler)
	or	a
	jp	nz,sr_busy
	ld	a,(sr_id)
	bit	7,a
	jp	z,sr_invalid
	ld	b,a
	and	#SR_GEN_MASK
	jp	z,sr_invalid
	ld	c,a
	ld	a,b
	and	#0x78
	rrca
	rrca
	rrca
	ld	e,a
	ld	a,(sr_code_depth)
	cp	e
	jp	z,sr_invalid
	jp	c,sr_invalid
	ld	a,e
	SR_FRAME sr_code_frames
	ld	a,(hl)
	cp	c
	jp	nz,sr_invalid
	inc	l
	ld	a,(hl)
	cp	#SR_OWNER
	jp	nz,sr_invalid
	inc	l
	ld	a,(hl)
	cp	#SR_PINNED_MAX*8
	jp	c,sr_invalid
	ld	a,(sr_code_top)
	cp	b
	jp	nz,sr_busy
	or	a
	ex	af,af'
	call	sr_code_leave
	call	sr_previous_code
	jp	sr_map_code

sr_dynamic_close:
	call	sr_validate_data_close
	ret	c
	ld	a,(sr_id)
	call	sr_dynamic_data_retire
	ld	a,(sr_zone)
	cp	#2
	jr	nz,4$
	call	sr_data5_close_resident
	call	sr_previous_data5
	jp	sr_map_data5
4$:
	call	sr_data6_close_resident
	call	sr_previous_data6
	jp	sr_map_data6

sr_validate_data_close:
	ld	a,(sr_cont_view)
	ld	b,a
	ld	a,(sr_id)
	cp	b
	jp	z,sr_busy
	bit	7,(hl)
	jp	z,sr_invalid
	bit	6,(hl)
	jr	nz,5$
	ld	a,(sr_dynamic_handler)
	or	a
	jp	nz,sr_invalid
5$:
	ld	hl,(sr_top)
	ld	a,(sr_id)
	cp	(hl)
	jp	nz,sr_busy
	or	a
	ret

sr_dynamic_replace:
	ld	a,(sr_old)
	ld	b,a
	ld	a,(sr_cont_view)
	cp	b
	jp	z,sr_busy
	ld	a,b
	call	sr_validate_row
	ret	c
	push	hl
	ld	de,#KOS_VIEW_ZONE
	add	hl,de
	ld	a,(sr_zone)
	cp	(hl)
	pop	hl
	jp	nz,sr_invalid
	bit	3,(hl)
	jp	nz,sr_invalid
	bit	7,(hl)
	jp	z,sr_invalid
	bit	6,(hl)
	jr	nz,6$
	ld	a,(sr_dynamic_handler)
	or	a
	jp	nz,sr_invalid
6$:
	ld	de,(sr_top)
	ld	a,(de)
	ld	b,a
	ld	a,(sr_old)
	cp	b
	jp	nz,sr_busy
	inc	hl
	inc	hl
	inc	hl
	ld	a,(hl)
	ld	(sr_below),a
	ld	a,(sr_old)
	call	sr_dynamic_data_retire
	ld	a,(sr_zone)
	cp	#2
	jr	nz,7$
	ld	a,(sr_data5_depth)
	dec	a
	SR_FRAME sr_data5_frames
	jr	8$
7$:
	ld	a,(sr_data6_depth)
	dec	a
	SR_FRAME sr_data6_frames
8$:
	inc	l
	inc	l
	ld	a,(sr_id)
	ld	(hl),a
	ld	hl,(sr_top)
	ld	(hl),a
	call	sr_publish_open
	call	sr_dynamic_page
	ld	a,(sr_zone)
	cp	#2
	jp	z,sr_map_data5
	jp	sr_map_data6

sr_dynamic_page:
	ld	hl,(sr_row)
	ld	de,#KOS_VIEW_PAGES
	add	hl,de
	ld	e,(hl)
	ret

sr_publish_open:
	ld	hl,(sr_row)
	ld	a,(sr_dynamic_handler)
	or	a
	ld	a,#SR_OPEN
	jr	z,9$
	or	#SR_HANDLER
9$:
	or	(hl)
	ld	(hl),a
	inc	hl
	inc	hl
	inc	hl
	ld	a,(sr_below)
	ld	(hl),a
	or	a
	ret

; Routine: sr_dynamic_data_retire
; A=validated DATA ID. Remove open/handler flags and return B=0.
; AF/DE/HL volatile. Caller retires frame and mapping separately. Preserve IFF.
sr_dynamic_data_retire::
	call	sr_view_lookup
	ld	a,(hl)
	and	#SR_GEN_MASK
	ld	(hl),a
	ld	b,#0
	ret

; Return the ordinary fixed prepared pool to serialized management C.
; Routine: _kos_system_views
; Return the fixed prepared pool in DE. No stack, DAT or IFF change.
_kos_system_views::
	ld	de,#sr_views
	ret

; A=mutable DATA6 root, with a stable continuation owned by the caller.
; Return DE=nonzero single-use serial or A=error with carry. The open row
; pins backing and the token reserves its close authority.
; Routine: sr_capture
; A=sole ordinary mutable DATA6 top on the linked foreground stack.
; Save the live boundary and publish a single-use serial after validating
; frame ownership. Returns DE=serial or A=error/carry. AF/BC/HL volatile.
; No remap or SP/IFF change.
sr_capture::
	ld	b,a
	ld	hl,#0
	add	hl,sp
	SR_STACK_RANGE 32,sr_busy
	ld	a,(sr_cont_view)
	or	a
	jp	nz,sr_busy
	ld	a,(sr_code_depth)
	ld	c,a
	ld	a,(sr_data5_depth)
	or	c
	jp	nz,sr_busy
	ld	a,(sr_data6_depth)
	cp	#1
	jp	nz,sr_busy
	ld	a,(sr_data6_top)
	cp	b
	jp	nz,sr_invalid
	call	sr_validate_row
	ret	c
	ld	a,(hl)
	and	#SR_OPEN | SR_HANDLER | SR_CODE
	cp	#SR_OPEN
	jp	nz,sr_invalid
	ld	de,(sr_cont_serial)
	inc	de
	ld	a,d
	or	e
	jp	z,sr_full
	ld	(sr_cont_serial),de
	ld	a,#1
	ld	(sr_cont_keep + 2),a
	ld	a,(sr_data6_top)
	ld	(sr_cont_view),a
	or	a
	ret

; DE=expected serial, A=0 consume / 1 abandon. Caller owns a stable SP
; and the continuation return; this leaf settles only the mapping lifetime.
; Routine: sr_settle
; DE=serial, A=0 consume or 1 abandon. Check the stable stack and token
; first, then unwind to the surviving boundary and discard the token.
; Return carry and A on refusal. AF/BC/DE/HL/AF' volatile, SP/IFF retained.
sr_settle::
	cp	#2
	jp	nc,sr_invalid
	ld	c,a
	exx
	ld	hl,#0
	add	hl,sp
	SR_STACK_RANGE 32,sr_settle_stack
	exx
	ld	a,c
	push	af
	ld	hl,(sr_cont_serial)
	or	a
	sbc	hl,de
	jr	nz,sr_settle_bad
	ld	a,(sr_cont_view)
	or	a
	jr	z,sr_settle_bad
	ld	b,a
	ld	a,(sr_data6_depth)
	or	a
	jr	z,sr_settle_bad
	ld	a,(sr_data6_frames + KOS_ACT_VIEW)
	cp	b
	jr	nz,sr_settle_bad
	ld	a,b
	call	sr_validate_row
	jr	c,sr_settle_bad
	bit	7,(hl)
	jr	z,sr_settle_bad
	ld	a,(sr_cont_view)
	ld	(sr_cont_keep + 5),a
	pop	af
	or	a
	ld	hl,#sr_cont_keep
	jr	z,sr_settle_unwind
	ld	hl,#sr_cont_drop
sr_settle_unwind:
	call	sr_partial_unwind_owned
	ret	c
	xor	a
	ld	(sr_cont_view),a
	ret
sr_settle_stack:
	exx
	jp	sr_busy
sr_settle_bad:
	pop	af
	jp	sr_invalid

sr_cont_drop:
	.db	0,0,0,0,0,0

	.area _DATA
sr_dynamic_state::
sr_dynamic_handler::
	.db	0
sr_id:
	.db	0
sr_op:
	.db	0
sr_old:
	.db	0
sr_row:
	.dw	0
sr_zone:
	.db	0
sr_top:
	.dw	0
sr_below:
	.db	0
sr_cont_view::
	.db	0
sr_cont_serial::
	.dw	0
sr_cont_keep:
	.ds	6
sr_dynamic_end::
sr_dynamic_size == sr_dynamic_end - sr_dynamic_state
_sr_views::
sr_views::
	.ds	SR_VIEW_MAX * KOS_VIEW_SIZE
sr_views_end::
