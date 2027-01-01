; Startup provider for the native system view and object pools.
	.module view_boot
	.include "hardware.inc"
	.include "memory.inc"
	.include "view_layout.inc"
	.include "view_core.inc"

	.globl sr_system_bootstrap, sr_system_publish_ready
	.globl sr_views, sr_view_lookup, sr_invalid, sr_busy
	.globl sr_system_ready, sr_manager_code_id, sr_manager_data_id
	.globl sr_manager_code_pages, sr_manager_data_page, sr_manager_data_bit
	.globl sr_manager_bindings_size
	.globl sr_home, sr_code_frames
	.globl sr_runtime_state, sr_dynamic_state, sr_runtime_size, sr_dynamic_size
	.globl _xmem_table, _shm_names, _private_objects, _shm_links

	.area _VIEW_BOOT

; Routine: sr_system_bootstrap
; HL = provider bytes (manager CODE ID, DATA6 ID, then the pinned views).
; DE = the prepared boot object rows. System bank established, metadata
; visible in 6, backing reserved by startup, IFF disabled. Caller owns
; linked provider data, boot mapping and stack throughout.
; Exit: carry clear on publication, or carry set and A=error. AF/BC/DE/HL
; volatile. No DAT writes, stack switch or IFF change.
sr_system_bootstrap::
	ld	a,(sr_system_ready)
	or	a
	jp	nz,sr_busy

	; Stage and check manager view IDs while the pool is unpublished.
	push	de
	ld	a,(hl)
	ld	(sr_manager_code_id),a
	inc	hl
	ld	a,(hl)
	ld	(sr_manager_data_id),a
	inc	hl
	ld	de,#sr_views
	ld	bc,#SR_PINNED_MAX * KOS_VIEW_SIZE
	ldir
	call	boot_bind_manager
	pop	hl
	jr	nc,boot_initialized
	; A rejected provider leaves the pool unpublished and clears staging.
	ld	hl,#sr_views
	ld	bc,#SR_PINNED_MAX * KOS_VIEW_SIZE
	call	boot_clear
	ld	hl,#sr_manager_code_id
	ld	bc,#sr_manager_bindings_size
	call	boot_clear
	jp	sr_invalid
boot_initialized:

	; Initialize the object/view tables, frame owners and continuation state.
	push	hl
	ld	hl,#_xmem_table
	ld	bc,#(SR_OBJECT_MAX - SR_APPLICATION_OBJECTS) * SR_OBJECT_SIZE
	call	boot_clear
	ld	hl,#_private_objects
	ld	bc,#(SR_TABLE_PAGES * TABLE_SIZE) + (SR_PROCESSES * SR_APPLICATION_OBJECTS)
	call	boot_clear
	ld	hl,#_shm_names
	ld	bc,#SR_PUBLICATIONS * SHM_SIZE
	call	boot_clear
	ld	hl,#_shm_links
	ld	bc,#SR_PROCESSES * SR_PUBLICATIONS
	call	boot_clear
	pop	hl
	ld	de,#_xmem_table
	ld	bc,#SR_BOOT_OBJECTS * SR_OBJECT_SIZE
	ldir
	ld	hl,#sr_views + SR_PINNED_MAX * KOS_VIEW_SIZE
	ld	bc,#SR_MUTABLE_VIEWS * KOS_VIEW_SIZE
	call	boot_clear
	ld	hl,#sr_runtime_state
	ld	bc,#sr_runtime_size
	call	boot_clear
	ld	hl,#sr_dynamic_state
	ld	bc,#sr_dynamic_size
	call	boot_clear
	ld	hl,#sr_code_frames
	ld	bc,#(SR_CODE_CAPACITY + SR_DATA_CAPACITY + SR_DATA6_CAPACITY) * KOS_ACT_SIZE
	call	boot_clear
	ld	hl,#sr_code_frames + KOS_ACT_PID
	ld	de,#KOS_ACT_SIZE
	ld	b,#SR_CODE_CAPACITY + SR_DATA_CAPACITY + SR_DATA6_CAPACITY
1$:
	ld	(hl),#SR_OWNER
	add	hl,de
	djnz	1$

	; Capture home backing and make readiness the final store.
	ld	hl,#KOS_DAT_SYSTEM + 3
	ld	de,#sr_home
	ld	bc,#4
	ldir
	ld	a,#1
sr_system_publish_ready::
	ld	(sr_system_ready),a
	or	a
	ret

; Routine: boot_clear
; HL = stable destination, BC = nonzero byte count. Zeroes the extent.
; AF/BC/DE/HL volatile, no DAT/SP/IFF change.
boot_clear:
	ld	(hl),#0
	dec	bc
	ld	a,b
	or	c
	ret	z
	ld	d,h
	ld	e,l
	inc	de
	ldir
	ret

; Routine: boot_bind_manager
; Check pinned manager CODE/DATA6 shapes and current metadata page, then
; save resolved pages and bitmap. AF/BC/DE/HL volatile. No DAT/SP/IFF change.
; Refusal returns a positive error in A and carry, with readiness clear.
boot_bind_manager:
	ld	a,(sr_manager_code_id)
	call	boot_pinned_row
	ret	c
	bit	3,(hl)
	jp	z,sr_invalid
	bit	7,(hl)
	jp	z,sr_invalid
	ld	de,#KOS_VIEW_ZONE
	add	hl,de
	ld	a,(hl)
	cp	#1
	jp	nz,sr_invalid
	ld	de,#KOS_VIEW_ENTRY - KOS_VIEW_ZONE
	add	hl,de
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
	ld	(sr_manager_code_pages),de

	ld	a,(sr_manager_data_id)
	call	boot_pinned_row
	ret	c
	ld	a,(hl)
	and	#SR_OPEN | SR_CODE
	jp	nz,sr_invalid
	ld	de,#KOS_VIEW_ZONE
	add	hl,de
	ld	a,(hl)
	cp	#3
	jp	nz,sr_invalid
	ld	de,#KOS_VIEW_ENTRY - KOS_VIEW_ZONE
	add	hl,de
	ld	a,(hl)
	cp	#6
	jp	nz,sr_invalid
	inc	hl
	ld	a,(hl)
	cp	#1
	jp	nz,sr_invalid
	inc	hl
	ld	a,(KOS_DAT_SYSTEM + 6)
	cp	(hl)
	jp	nz,sr_invalid
	ld	(sr_manager_data_page),a
	ld	a,(sr_manager_data_id)
	rrca
	rrca
	rrca
	and	#15
	sub	#3
	jp	c,sr_invalid
	ld	b,a
	ld	a,#1
	jr	z,3$
2$:
	add	a,a
	djnz	2$
3$:
	ld	(sr_manager_data_bit),a
	or	a
	ret

; Routine: boot_pinned_row
; A = manager view ID. HL returns a live pinned system row or carry and
; EINVAL. AF/BC/DE volatile. Fixed records, stable SP, unchanged DAT/IFF.
boot_pinned_row:
	cp	#SR_PINNED_MAX * 8
	jp	nc,sr_invalid
	ld	b,a
	and	#SR_GEN_MASK
	jp	z,sr_invalid
	ld	a,b
	call	sr_view_lookup
	ld	a,(hl)
	xor	b
	and	#SR_GEN_MASK
	jp	nz,sr_invalid
	inc	hl
	ld	a,(hl)
	dec	hl
	cp	#SR_OWNER
	jp	nz,sr_invalid
	or	a
	ret

; Routine: _kos_views_bootstrap
; SDCC: HL=prepared input, DE=boot object rows, DE returns status.
; The caller holds boot CODE, DATA6 and common SP with IRQs masked.
; Clobbers AF/BC/HL, preserves IX/IY, DAT and IFF.
_kos_views_bootstrap::
	call	sr_system_bootstrap
	ld	de,#0
	ret	nc
	neg
	ld	e,a
	dec	d
	ret
