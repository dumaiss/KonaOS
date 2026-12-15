; Foreground system activation for generated pinned bindings.
; Pinned rows are immutable. DATA below/open state belongs to the active
; frame and membership bitmap. Each zone has its own direct-indexed stack.
	.module view_static
	.include "hardware.inc"
	.include "memory.inc"
	.include "view_layout.inc"
	.include "view_core.inc"

	.globl sr_view_lookup, sr_views
	.globl sr_dynamic_data_retire
	.globl sr_previous_code, sr_previous_data5, sr_previous_data6
	.globl sr_full_reset, sr_partial_unwind, sr_partial_unwind_owned
	.globl sr_cont_view
	.globl sr_invalid, sr_full, sr_busy
	.globl sr_code_frames, sr_data5_frames, sr_data6_frames
	.globl sr_code_depth, sr_data5_depth, sr_data6_depth
	.globl sr_code_top, sr_data5_top, sr_data6_top
	.globl sr_pinned_open, sr_home, sr_runtime_state, sr_runtime_end, sr_frames_end
	.globl sr_code_enter, sr_code_admitted, sr_code_leave
	.globl sr_map_code, sr_map_data5, sr_map_data6
	.globl sr_data5_open, sr_data6_open, sr_data5_close, sr_data6_close
	.globl sr_data5_open_resident, sr_data6_open_resident
	.globl sr_data5_close_resident, sr_data6_close_resident
	.globl _kos_system_scopes_active

	.area _CODE

; Routine: sr_busy
; Return A=EBUSY/carry from a checked refusal. AF volatile, no other state change.
sr_busy::
	ld	a,#SR_EBUSY
	scf
	ret
; Routine: sr_full
; Return A=ENOSPC/carry from a capacity refusal. AF volatile, no other state change.
sr_full::
	ld	a,#SR_ENOSPC
	scf
	ret
; Routine: sr_invalid
; Return A=EINVAL/carry from a validation refusal. AF volatile, no other state change.
sr_invalid::
	ld	a,#SR_EINVAL
	scf
	ret

; C = pinned (or separately validated mutable) ID, DE = prepared pages.
; Carry in AF' selects the mapper. No general-purpose validation here.
; Routine: sr_code_admitted
; C=prepared view ID, DE=paired pages, AF' carry selects remap.
; Fixed serialized caller has checked depth and owns stable SP and return.
; Push a generation frame and publish its top before writing DAT. AF/BC/HL
; and AF' volatile. IFF unchanged. See sr_code_enter for the checked push.
sr_code_admitted::
	ld	a,(sr_code_depth)
	jr	sr_code_push
; Routine: sr_code_enter
; As sr_code_admitted, with capacity checked before any frame or DAT store.
; On full A=ENOSPC/carry. Snapshot predecessor and publish the new cookie
; before updating the mirror and emitting either OUT.
sr_code_enter::
	ld	a,(sr_code_depth)
	cp	#SR_CODE_CAPACITY
	jp	nc,sr_full
sr_code_push:
	add	a,a
	add	a,a
	ld	b,a
	add	a,#<sr_code_frames
	ld	l,a
	ld	h,#>sr_code_frames
	ld	a,(hl)
	rrca
	rrca
	rrca
	inc	a
	and	#SR_GEN_MASK
	jr	nz,1$
	inc	a
1$:
	ld	(hl),a
	ld	a,b
	add	a,a
	or	(hl)
	or	#SR_COOKIE
	ld	b,a
	inc	l
	inc	l
	ld	(hl),c
	inc	l
	ld	a,(sr_code_top)
	ld	(hl),a
	ld	a,b
	ld	(sr_code_top),a
	ld	hl,#sr_code_depth
	inc	(hl)
	jr	sr_code_map_mode

; DE = saved predecessor pages, private generated balanced return.
; Routine: sr_code_leave
; DE=actual predecessor pages, AF' carry selects mapper. Caller proved top
; and stack stability. Retire cookie before restoring mapping. AF/BC/HL and
; AF' volatile. No IFF/SP change. This is a private balanced return leaf.
sr_code_leave::
	ld	a,(sr_code_depth)
	dec	a
	SR_FRAME sr_code_frames
	ld	a,(hl)
	rlca
	rlca
	rlca
	ld	(hl),a
	inc	l
	inc	l
	inc	l
	ld	a,(hl)
	ld	(sr_code_top),a
	ld	hl,#sr_code_depth
	dec	(hl)
sr_code_map_mode:
	ex	af,af'
	ret	nc
; Routine: sr_map_code
; DE=prepared pages for system entries3–4. Fixed system caller, stable SP.
; Update each changed mirror before its DAT write, in ascending slot order.
; AF/BC/HL volatile. IFF unchanged, no activation changes.
sr_map_code::
	ld	hl,#KOS_DAT_SYSTEM + 3
	ld	bc,#3
	ld	a,(hl)
	cp	e
	jr	z,sr_map_code_second
	ld	(hl),e
sr_map_code3_out::
	out	(c),e
sr_map_code_second:
	inc	l
	inc	c
	ld	a,(hl)
	cp	d
	ret	z
	ld	(hl),d
sr_map_code4_out::
	out	(c),d
	or	a
	ret

; A static view has one assigned bitmap bit; a validated mutable OPEN
; passes zero and publishes its separately validated descriptor flag.
	.macro SR_DATA_PUSH base, depth, top, capacity
	ld	a,(sr_pinned_open)
	ld	d,a
	and	b
	jp	nz,sr_busy
	ld	a,(depth)
	cp	#capacity
	jp	nc,sr_full
	SR_FRAME base
	ld	(hl),#1
	inc	l
	inc	l
	ld	(hl),c
	inc	l
	ld	a,(top)
	ld	(hl),a
	ld	a,c
	ld	(top),a
	ld	hl,#depth
	inc	(hl)
	ld	a,d
	or	b
	ld	(sr_pinned_open),a
	.endm

	.macro SR_DATA_POP base, depth, top
	ld	a,(depth)
	dec	a
	SR_FRAME base
	ld	(hl),#0
	inc	l
	inc	l
	inc	l
	ld	a,(hl)
	ld	(top),a
	ld	hl,#depth
	dec	(hl)
	ld	a,(sr_pinned_open)
	xor	b
	ld	(sr_pinned_open),a
	.endm

	.macro SR_DATA_MAP n, pending
	ld	hl,#KOS_DAT_SYSTEM + n
	ld	a,(hl)
	cp	e
	ret	z
	ld	bc,#n
	ld	(hl),e
pending::
	out	(c),e
	or	a
	ret
	.endm

; Routine: sr_data5_open
; B=pinned membership bit or zero for validated mutable, C=view ID, E=page.
; Fail before changes if already open or full. Publish frame/top/membership
; before the mirror-first remap. AF/BC/HL/D volatile, stable system SP/IFF.
sr_data5_open::
	SR_DATA_PUSH sr_data5_frames,sr_data5_depth,sr_data5_top,SR_DATA_CAPACITY
	jr	sr_map_data5
; Routine: sr_data5_close
; B=membership bit or zero, E=predecessor page. Caller owns validated top.
; Pop frame and clear membership before remap. AF/BC/HL volatile; SP/IFF unchanged.
sr_data5_close::
	SR_DATA_POP sr_data5_frames,sr_data5_depth,sr_data5_top
; Routine: sr_map_data5
; E=prepared system DATA5 page. Mirror first, OUT only when page changes.
; AF/BC/HL volatile, stable system SP/IFF. No frame changes.
sr_map_data5::
	SR_DATA_MAP 5,sr_map_data5_out
; Routine: sr_data6_open
; Open DATA6 under the sr_data5_open contract, using the DATA6 frame stack.
sr_data6_open::
	SR_DATA_PUSH sr_data6_frames,sr_data6_depth,sr_data6_top,SR_DATA6_CAPACITY
	jr	sr_map_data6
; Routine: sr_data6_close
; Close DATA6 under the sr_data5_close contract.
sr_data6_close::
	SR_DATA_POP sr_data6_frames,sr_data6_depth,sr_data6_top
; Routine: sr_map_data6
; E=prepared system DATA6 page. Mirror first, OUT only when page changes.
; AF/BC/HL volatile, stable system SP/IFF. No frame changes.
sr_map_data6::
	SR_DATA_MAP 6,sr_map_data6_out
; Routine: sr_data5_open_resident
; Use sr_data5_open admission and frame publication without remapping.
; Caller proved page is already visible. AF/HL/D volatile, SP/IFF unchanged.
sr_data5_open_resident::
	SR_DATA_PUSH sr_data5_frames,sr_data5_depth,sr_data5_top,SR_DATA_CAPACITY
	ret
; Routine: sr_data5_close_resident
; Use sr_data5_close frame pop after validating top, with no DAT writes.
; AF/HL volatile. The caller owns subsequent remaps. SP/IFF unchanged.
sr_data5_close_resident::
	SR_DATA_POP sr_data5_frames,sr_data5_depth,sr_data5_top
	ret
; Routine: sr_data6_open_resident
; Open resident DATA6 under the sr_data5_open_resident contract.
sr_data6_open_resident::
	SR_DATA_PUSH sr_data6_frames,sr_data6_depth,sr_data6_top,SR_DATA6_CAPACITY
	ret
; Routine: sr_data6_close_resident
; Close resident DATA6 under the sr_data5_close_resident contract.
sr_data6_close_resident::
	SR_DATA_POP sr_data6_frames,sr_data6_depth,sr_data6_top
	ret

; A = validated view ID, including pinned and mutable system IDs. Internal
; unwind and validation can resolve a top. Generated hot enters do not.
; Routine: sr_view_lookup
; A=validated native view ID. HL=borrowed fixed row. AF/DE volatile.
; No lookup validation, DAT write, SP switch or IFF change.
sr_view_lookup::
	and	#0x78
	rrca
	rrca
	rrca
	ld	e,a
	ld	d,#0
	ld	l,a
	ld	h,d
	add	hl,hl
	add	hl,de
	add	hl,hl
	add	hl,hl
	add	hl,de
	ld	de,#sr_views
	add	hl,de
	ret


; Recover canonical backing from the current predecessor identity. These
; are used only by validated mutable operations and nonreturning unwind.
; Routine: sr_previous_code
; Return predecessor CODE pair in DE, using a validated top or home.
; AF/HL volatile, BC/IFF retained. No DAT change.
sr_previous_code::
	ld	a,(sr_code_top)
	or	a
	jr	z,3$
	and	#0x78
	rrca
	rrca
	rrca
	SR_FRAME sr_code_frames
	inc	l
	inc	l
	ld	a,(hl)
	call	sr_view_lookup
	ld	de,#KOS_VIEW_PAGES
	add	hl,de
	ld	e,(hl)
	inc	hl
	ld	d,(hl)
	ret
3$:
	ld	de,(sr_home)
	ret
; Routine: sr_previous_data5
; Return DATA5 predecessor page in E from coherent top or home.
; AF/DE/HL volatile. No DAT or stack switch, IFF preserved.
sr_previous_data5::
	ld	a,(sr_data5_top)
	ld	de,(sr_home + 2)
	jr	sr_previous_data
; Routine: sr_previous_data6
; Return DATA6 predecessor under the sr_previous_data5 contract.
sr_previous_data6::
	ld	a,(sr_data6_top)
	ld	de,(sr_home + 2)
	ld	e,d
sr_previous_data:
	or	a
	ret	z
	call	sr_view_lookup
	ld	de,#KOS_VIEW_PAGES
	add	hl,de
	ld	e,(hl)
	ret

; Single-use boundary owned by the continuation caller:
;   code/data5/data6 depths followed by their retained top identities.
; HL addresses six stable bytes. Previously captured prefixes are live
; obligations; caller prohibits close/replace within them until settled.
; Return with the checked retained DAT and unchanged SP/IFF. A caller
; selecting a private SP must do so after this fixed primitive returns.
; Routine: sr_full_reset
; Unwind all scopes through sr_partial_unwind with an empty boundary.
; A retained continuation prevents admission. Same register/stack rules.
sr_full_reset::
	ld	hl,#sr_empty_boundary
; Routine: sr_partial_unwind
; HL=stable boundary (three depths and three tops). Refuse with carry
; when a continuation owns the boundary, then follow sr_partial_unwind_owned.
sr_partial_unwind::
	ld	a,(sr_cont_view)
	or	a
	jp	nz,sr_busy
; Only the checked continuation settlement may enter with a live token.
; Routine: sr_partial_unwind_owned
; HL=stable boundary owned by the calling continuation. Verify all retained
; identities before retirement. Pop CODE, DATA5 and DATA6 scopes, then map
; their surviving predecessors before returning. AF/BC/DE/HL/AF' volatile.
; Preserve IX/IY and IFF. Stack stays fixed while all windows change.
sr_partial_unwind_owned::
	push	ix
	push	hl
	pop	ix
	ld	a,(sr_code_depth)
	cp	0(ix)
	jp	c,sr_bad_boundary
	ld	a,0(ix)
	or	a
	jr	z,4$
	dec	a
	ld	c,a
	SR_FRAME sr_code_frames
	ld	a,c
	add	a,a
	add	a,a
	add	a,a
	or	(hl)
	or	#SR_COOKIE
4$:
	cp	3(ix)
	jp	nz,sr_bad_boundary
	ld	a,(sr_data5_depth)
	cp	1(ix)
	jp	c,sr_bad_boundary
	ld	a,1(ix)
	or	a
	jr	z,5$
	dec	a
	SR_FRAME sr_data5_frames
	inc	l
	inc	l
	ld	a,(hl)
5$:
	cp	4(ix)
	jp	nz,sr_bad_boundary
	ld	a,(sr_data6_depth)
	cp	2(ix)
	jp	c,sr_bad_boundary
	ld	a,2(ix)
	or	a
	jr	z,6$
	dec	a
	SR_FRAME sr_data6_frames
	inc	l
	inc	l
	ld	a,(hl)
6$:
	cp	5(ix)
	jp	nz,sr_bad_boundary
sr_unwind_code:
	ld	a,(sr_code_depth)
	cp	0(ix)
	jr	z,sr_unwind_data5
	or	a
	ex	af,af'
	call	sr_code_leave
	jr	sr_unwind_code
sr_unwind_data5:
	ld	a,(sr_data5_depth)
	cp	1(ix)
	jr	z,sr_unwind_data6
	ld	a,(sr_data5_top)
	call	sr_retire_open_data
	call	sr_data5_close_resident
	jr	sr_unwind_data5
sr_unwind_data6:
	ld	a,(sr_data6_depth)
	cp	2(ix)
	jr	z,sr_unwind_map
	ld	a,(sr_data6_top)
	call	sr_retire_open_data
	call	sr_data6_close_resident
	jr	sr_unwind_data6
sr_unwind_map:
	call	sr_previous_code
	call	sr_map_code
	call	sr_previous_data5
	call	sr_map_data5
	call	sr_previous_data6
	call	sr_map_data6
	pop	ix
	or	a
	ret
sr_bad_boundary:
	pop	ix
	jp	sr_invalid

; For a pinned slot return B = its assigned membership bit. For mutable
; DATA, retire its ordinary OPEN/HANDLER flag and return B = zero.
sr_retire_open_data:
	cp	#SR_PINNED_MAX * 8
	jp	nc,sr_dynamic_data_retire
	and	#0x78
	rrca
	rrca
	rrca
	sub	#3
	ld	b,a
	ld	a,#1
	jr	z,8$
7$:
	add	a,a
	djnz	7$
8$:
	ld	b,a
	ret
sr_empty_boundary:
	.db	0,0,0,0,0,0

; Routine: sr_code_driver_enter
; A=preflighted CODE depth, C=generated pinned ID, DE=pages. The driver
; wrapper always switches to the target binding. Publish and map the first
; frame directly, or use the shared push in mapped mode when nested.
; Clobbers match sr_code_admitted.
; Stable system stack and unchanged IFF.
sr_code_driver_enter::
	or	a
	jr	nz,driver_code_nested
	ld	hl,#sr_code_frames
	ld	a,(hl)
	rrca
	rrca
	rrca
	inc	a
	and	#SR_GEN_MASK
	jr	nz,driver_code_generation
	inc	a
driver_code_generation:
	ld	(hl),a
	or	#SR_COOKIE
	inc	l
	inc	l
	ld	(hl),c
	inc	l
	ld	(hl),#0
	ld	(sr_code_top),a
	ld	a,#1
	ld	(sr_code_depth),a
	jp	sr_map_code
driver_code_nested:
	scf
	ex	af,af'
	ld	a,(sr_code_depth)
	jp	sr_code_push

; Routine: sr_code_driver_leave
; DE=captured predecessor pages. The driver wrapper always restores its
; predecessor pair. Retire and map directly, or use the shared mapped pop
; when nested.
; Clobbers match sr_code_leave. SP and IFF stay unchanged.
sr_code_driver_leave::
	ld	a,(sr_code_depth)
	dec	a
	jr	nz,driver_code_release_nested
	ld	hl,#sr_code_frames
	ld	a,(hl)
	rlca
	rlca
	rlca
	ld	(hl),a
	xor	a
	ld	(sr_code_top),a
	ld	(sr_code_depth),a
	jp	sr_map_code
driver_code_release_nested:
	scf
	ex	af,af'
	jp	sr_code_leave

; Routine: sr_data5_driver_open
; B=pinned membership, C=view ID, E=backing. Hold a stable caller stack.
; Checked first DATA frame uses a zero predecessor and the same membership
; publication as sr_data5_open. Other depths use sr_data5_open. No IFF change.
sr_data5_driver_open::
	ld	a,(sr_data5_depth)
	or	a
	jp	nz,sr_data5_open
	ld	hl,#((SR_OWNER * 256) + 1)
	ld	(sr_data5_frames),hl
	ld	h,#0
	ld	l,c
	ld	(sr_data5_frames + KOS_ACT_VIEW),hl
	ld	a,c
	ld	(sr_data5_top),a
	ld	a,#1
	ld	(sr_data5_depth),a
	ld	a,(sr_pinned_open)
	or	b
	ld	(sr_pinned_open),a
	jp	sr_map_data5

; Routine: sr_data5_driver_close
; B=pinned membership, E=the captured page. Pop the first DATA5 row directly,
; or use the shared pop for other depths. Keep the same canonical stack and
; bitmap. SP and IFF unchanged; clobbers match sr_data5_close.
sr_data5_driver_close::
	ld	a,(sr_data5_depth)
	dec	a
	jp	nz,sr_data5_close
	ld	(sr_data5_frames),a
	ld	(sr_data5_top),a
	ld	(sr_data5_depth),a
	ld	a,(sr_pinned_open)
	xor	b
	ld	(sr_pinned_open),a
	jp	sr_map_data5

; Routine: _kos_system_scopes_active
; Return nonzero in A if a foreground activation, DATA opening or captured
; continuation is live. AF/HL volatile. Preserve SP, DAT and IFF. IRQs use
; their own mapping save/restore and do not publish these foreground rows.
_kos_system_scopes_active::
	ld	hl,#sr_code_depth
	ld	a,(hl)
	ld	hl,#sr_data5_depth
	or	(hl)
	ld	hl,#sr_data6_depth
	or	(hl)
	ld	hl,#sr_cont_view
	or	(hl)
	ret

	.area _VIEW_FRAMES
sr_code_frames::
	.ds SR_CODE_CAPACITY * KOS_ACT_SIZE
sr_data5_frames::
	.ds SR_DATA_CAPACITY * KOS_ACT_SIZE
sr_data6_frames::
	.ds SR_DATA6_CAPACITY * KOS_ACT_SIZE
sr_frames_end::

	.area _DATA
sr_runtime_state::
sr_code_depth::
	.ds	1
sr_data5_depth::
	.ds	1
sr_data6_depth::
	.ds	1
sr_code_top::
	.ds	1
sr_data5_top::
	.ds	1
sr_data6_top::
	.ds	1
sr_pinned_open::
	.ds	1
sr_runtime_end::
sr_runtime_size == sr_runtime_end - sr_runtime_state
sr_home::
	.ds	4
