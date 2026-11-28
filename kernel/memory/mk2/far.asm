; -----------------------------------------------------------------------------
; KonaOS far window: the Zephyr-80 Mk2 realization of a mapping handle.
;
; The far window is logical 8000h-BFFFh of a program, working entries 12
; and 13 (architecture 2.7.6).  SYS_XMEM_MAP and SYS_SEG_MAP (kernel/
; syscall/xmem.c) turn one of the caller's mappable objects or far-code
; segments into a mapping handle: they fill the object's row of
; _kos_far_table with the pages the window shows and return the handle,
; one byte, (row << 3) | generation.  The program opens the window with
; kos_far_map, which names no page: the handle is logical and this
; routine, in common memory, realizes it.  Handle 0 is the program's own
; memory (its image's entries 4 and 5), so passing back the handle a call
; returned closes what that call opened.
;
; Programs reach kos_far_map through the page-0 vector every program
; page-0 image carries (KOS_FAR_VECTOR, 0028h: RST 28h), _kos_far_vector
; below, which exec copies there (kernel/process/exec.c).
;
; _kos_far_current is the running program's handle; the process lifecycle
; keeps it per process across exec (kernel/process/process.c) and an event
; frame keeps it across a delivery (kernel/event/event_common.asm).
;
; The same vector opens and closes the program's zone views (H = 1 OPEN,
; 2 CLOSE, L = the view id; kernel/memory/mk2/view.h): kos_far_map hands
; them to a common stub that runs kos_map_op, in the fixed region, with
; the system bank selected and SP on kos_map_stack; the H = 0 path above
; never reaches it.
; -----------------------------------------------------------------------------

	.module far_mk2
	.include "hardware.inc"
	.include "memory.inc"
	.include "map_ops.inc"

	.globl _kos_dat_running
	.globl _kos_dat_images
	.globl _kos_zone_state
	.globl _kos_event_in_handler
	.globl _process_running_pid

; Rows of the far table: one per extended-memory object (XMEM_MAX_OBJECTS,
; kernel/syscall/xmem.c), each {generation, page of 8000h, page of A000h};
; generation 0 is a row with no handle, 1-7 a live one.
KOS_FAR_ROWS     = 32
KOS_FAR_ROW_SIZE = 3

; The view pool (kernel/memory/mk2/view.h struct kos_view, KOS_VIEW_*).
KOS_VIEW_MAX     = 16
KOS_VIEW_SIZE    = 13
KOS_VIEW_PID     = 1
KOS_VIEW_ZONE    = 2
KOS_VIEW_BELOW   = 3
KOS_VIEW_ENTRY   = 5
KOS_VIEW_PAGES   = 7
KOS_VIEW_GEN_MASK = 0x07
KOS_VIEW_HANDLER = 0x40
KOS_VIEW_OPEN    = 0x80
; A zone row (view.h struct kos_zone_state): plan[4], then top[4].
KOS_ZONES_MAX    = 4
KOS_ZONE_ROW     = 8
; abi/kos/xmem.h KOS_VIEW_OP_*, abi/kos/errno.h.
KOS_VIEW_OP_OPEN  = 1
KOS_VIEW_OP_CLOSE = 2
VIEW_EINVAL      = 0x02		; KOS_EINVAL
VIEW_EBUSY       = 0x04		; KOS_EBUSY

; The view stub's stack (common): an NMI with the RT handler's
; KOS_RT_STACK_MAX bytes (the body pushes nothing), and two spare words;
; the program's SP is kept just above it.
KOS_MAP_STACK_SIZE = 8

	.ifne	(KOS_DAT_CACHED >> 8) - (KOS_DAT_SYSTEM >> 8)
	.error	1	; view_write steps from KOS_DAT_CACHED to a mirror
	.endif

	.area _CODE

; The three bytes every program page-0 image carries at KOS_FAR_VECTOR
; (C name kos_far_vector): the far-window entry, RST 28h.
_kos_far_vector::
	.db	0xC3			; JP kos_far_map
	.dw	kos_far_map

	.area _COMMON

; ---------------------------------------------------------------------------
; kos_far_map - open the far window onto a mapping handle.
;
; Entry: the program's context (working bank), any interrupt state;
;        HL = a handle from SYS_XMEM_MAP or SYS_SEG_MAP (H = 0), or 0 for
;        the program's own pages.  H != 0 is a view operation (far_view).
; Exit:  carry clear, HL = the handle in force before; or carry set and
;        nothing changed (a handle that names no live row).
; The window, its mirrors and the handle change with interrupts masked;
; the caller's interrupt state comes back.  The mirrors are written before
; each OUT (KOS_DAT_REMAP).  With handle 0 the window shows the running
; image's pages again, and the cached-image identity names that image
; unless a zone shows a view (_kos_dat_home).
; Clobbers: AF, BC, DE.
; ---------------------------------------------------------------------------
kos_far_map::
	push	hl			; the handle
	ld	a,h
	or	l
	jr	nz,far_object
	ld	hl,(_kos_dat_running)
	ld	bc,#4			; the image's entries 4 and 5
	add	hl,bc
	jr	far_pages
far_object:
	ld	a,h			; (row << 3) | generation, H = 0
	or	a
	jr	nz,far_view
	ld	a,l
	and	#0x07
	jr	z,far_refuse
	ld	c,a			; C = the generation
	xor	l
	rrca
	rrca
	rrca
	ld	l,a			; HL = the row
	ld	d,h
	ld	e,l
	add	hl,hl
	add	hl,de			; KOS_FAR_ROW_SIZE * row
	ld	de,#_kos_far_table
	add	hl,de
	ld	a,(hl)
	cp	c
	jr	nz,far_refuse
	inc	hl
far_pages:
	ld	d,(hl)			; the page of 8000h
	inc	hl
	ld	e,(hl)			; the page of A000h
	; IFF2 is read up to three times: on the board an interrupt accepted
	; right after LD A,I makes that read report 0.
	ld	a,i
	jp	pe,far_iff
	ld	a,i
	jp	pe,far_iff
	ld	a,i
far_iff:
	di
	push	af			; P/V = the caller's IFF2
	ld	a,d
	KOS_DAT_REMAP KOS_DAT_FAR_ENTRY
	ld	a,e
	KOS_DAT_REMAP KOS_DAT_FAR_ENTRY+1
	pop	bc			; C = the caller's flags
	pop	de			; DE = the handle
	ld	hl,(_kos_far_current)
	ld	(_kos_far_current),de
	ld	a,d
	or	e
	jr	nz,far_done
	push	hl
	ld	hl,(_kos_dat_home)	; the running image, 0 while a view shows
	ld	(KOS_DAT_CACHED),hl
	pop	hl
far_done:
	push	bc
	pop	af
	jp	po,far_masked
	ei
far_masked:
	or	a
	ret
far_refuse:
	pop	hl
	scf
	ret

; H != 0: a view operation, the handle's push still on the stack.  The
; body runs in the system bank, where the program stack's address shows
; a system page, so SP moves to common first; the body comes back to
; kos_map_back with HL = 0, D = 00h (done) or FFh (refused, E = the
; error) and BC = the control register's port.
far_view:
	pop	hl			; H = the operation, L = the view id
	ld	a,i
	jp	pe,view_iff
	ld	a,i
	jp	pe,view_iff
	ld	a,i
view_iff:
	di
	push	af			; P/V = the caller's IFF2
	ld	(kos_map_sp),sp
	ld	sp,#kos_map_stack_top
	ld	a,#KOS_DAT_CTL_SYSTEM
	KOS_DAT_SELECT
	jp	kos_map_op
kos_map_back::
	ld	a,#KOS_DAT_CTL_WORKING
	KOS_DAT_SELECT_BC
	ld	sp,(kos_map_sp)
	pop	af
	jp	po,view_masked
	ei
view_masked:
	ld	a,d
	rra				; carry = refused
	ld	a,e
	ret

	.area _COMMON_DATA

; The running program's mapping handle (0: its own pages).
_kos_far_current::
	.ds	2
; What the handle-0 operation names as the working bank's image
; (kernel/memory/mk2/view.h kos_dat_home).
_kos_dat_home::
	.ds	2
_kos_far_table::
	.ds	KOS_FAR_ROWS * KOS_FAR_ROW_SIZE
_kos_far_table_end::
kos_map_stack::
	.ds	KOS_MAP_STACK_SIZE
kos_map_stack_top::
kos_map_sp:
	.ds	2

	.area _DATA

; The view pool (kernel/memory/mk2/view.h kos_views).
_kos_views::
	.ds	KOS_VIEW_MAX * KOS_VIEW_SIZE
_kos_views_end::
; The running process's zone tops and event-handler flag
; (kernel/memory/mk2/view.h kos_view_tops, kos_view_handler).
_kos_view_tops::
	.ds	2
_kos_view_handler::
	.ds	2

	.area _CODE

; ---------------------------------------------------------------------------
; kos_map_op - a view operation for the running program (far_view).
;
; Entry: H = KOS_VIEW_OP_OPEN or KOS_VIEW_OP_CLOSE, L = the view id
;        ((index << 3) | generation); the system bank, interrupts masked,
;        SP on kos_map_stack.
; OPEN pushes the view on its zone's stack and shows its pages; CLOSE
; pops it and shows the view below it, or the program's own pages (its
; image row).  Either writes exactly the zone's working entries,
; ascending, mirror first, the cached-image identity dropped before the
; first; afterwards the identity is the running image again when no zone
; shows a view and the far window shows the program's own pages.
; Exit:  to kos_map_back with HL = 0, BC = the control register's port
;        (KOS_DAT_CONTROL_BC); D = 00h, or D = FFh and E = KOS_EINVAL or
;        KOS_EBUSY with nothing changed.  Clobbers: AF, BC, DE, HL.
; ---------------------------------------------------------------------------

; A = index << 3 -> HL = the view record (index * KOS_VIEW_SIZE: at most
; 195).  D, E, F.
	.macro	VIEW_RECORD
	ld	e,a			; 8 * index
	rrca
	ld	d,a			; 4 * index
	rrca
	rrca
	add	a,d
	add	a,e			; 13 * index
	ld	hl,#_kos_views
	add	a,l
	ld	l,a
	adc	a,h
	sub	l
	ld	h,a
	.endm

; A = the zone's pages (1-6), C = its first working entry, DE = the pages
; to show: drop the cached-image identity, then write the entries from C
; on, ascending, each mirror before its OUT.  AF, B, C, DE, HL.
	.macro	VIEW_WRITE ?w1, ?w2, ?w3, ?w4, ?w5
	ld	hl,#KOS_DAT_CACHED + 1
	ld	(hl),#0
	ld	b,a
	ld	a,c
	add	a,#<KOS_DAT_SYSTEM
	ld	l,a			; HL = entry C's mirror
	ld	a,b
	cp	#2
	jr	z,w2
	cp	#1
	jr	z,w1
	cp	#3
	jr	z,w3
	cp	#4
	jr	z,w4
	cp	#5
	jr	z,w5
	KOS_DAT_SET_NEXT
w5:
	KOS_DAT_SET_NEXT
w4:
	KOS_DAT_SET_NEXT
w3:
	KOS_DAT_SET_NEXT
w2:
	KOS_DAT_SET_NEXT
w1:
	KOS_DAT_SET_NEXT
	.endm

; The checks both operations make: L = a live view id of the running
; process -> HL = its record, C = the id; else to op_einval.  A, F, D, E.
	.macro	VIEW_CHECK
	ld	a,l
	and	#KOS_VIEW_GEN_MASK
	jp	z,op_einval		; generation 0: no view
	ld	c,l			; C = the id
	xor	l			; index << 3
	cp	#KOS_VIEW_MAX << 3
	jp	nc,op_einval
	VIEW_RECORD
	ld	a,(hl)
	xor	c
	and	#KOS_VIEW_GEN_MASK
	jp	nz,op_einval		; free or another generation
	inc	hl
	ld	a,(_process_running_pid)
	cp	(hl)
	jp	nz,op_einval		; another process's
	dec	hl
	.endm

; HL = the record + 2 (its zone) -> DE = the zone's top.  A, F.
	.macro	VIEW_TOP
	ld	de,(_kos_view_tops)
	ld	a,(hl)			; zone 1-4
	dec	a
	add	a,e
	ld	e,a
	adc	a,d
	sub	e
	ld	d,a
	.endm

kos_map_op::
	dec	h
	jp	nz,op_close
	; OPEN: a live view that is not on a stack already.
	VIEW_CHECK
	bit	7,(hl)			; KOS_VIEW_OPEN
	jp	nz,op_ebusy
	ld	de,(_kos_view_handler)
	ld	a,(de)
	or	a
	ld	a,#KOS_VIEW_OPEN
	jr	z,op_open_flags
	ld	a,#KOS_VIEW_OPEN | KOS_VIEW_HANDLER
op_open_flags:
	or	(hl)
	ld	(hl),a
	inc	hl
	inc	hl
	VIEW_TOP
	ld	a,(de)			; below = the zone's top
	inc	hl
	ld	(hl),a
	ld	a,c			; top = this view
	ld	(de),a
	inc	hl
	inc	hl
	ld	c,(hl)			; C = the first entry
	inc	hl
	ld	a,(hl)			; A = the zone's pages
	inc	hl
	ex	de,hl			; DE = the view's pages
	ld	hl,#0			; a view shows: no image
	ld	(_kos_dat_home),hl
op_write:				; also CLOSE to the view below
	VIEW_WRITE
op_done:
	ld	hl,#0
	ld	d,h
	KOS_DAT_CONTROL_BC
	jp	kos_map_back

op_ebusy:
	ld	e,#VIEW_EBUSY
	jr	op_refuse
op_einval:
	ld	e,#VIEW_EINVAL
op_refuse:
	ld	hl,#0
	ld	d,#0xFF
	KOS_DAT_CONTROL_BC
	jp	kos_map_back

op_close:
	dec	h			; H = KOS_VIEW_OP_CLOSE
	jp	nz,op_einval
	; CLOSE: an open view, opened in the running handler if one runs,
	; on top of its zone's stack.
	VIEW_CHECK
	ld	a,(hl)
	rla				; carry = KOS_VIEW_OPEN
	jp	nc,op_einval
	rla				; carry = KOS_VIEW_HANDLER
	jr	c,op_close_top
	ld	de,(_kos_view_handler)	; opened outside the running handler
	ld	a,(de)
	or	a
	jp	nz,op_einval
op_close_top:
	inc	hl
	inc	hl
	VIEW_TOP
	ld	a,(de)
	cp	c
	jp	nz,op_ebusy		; not the zone's last opened view
	dec	hl
	dec	hl
	ld	a,(hl)
	and	#KOS_VIEW_GEN_MASK	; neither OPEN nor HANDLER
	ld	(hl),a
	inc	hl
	inc	hl
	inc	hl
	ld	a,(hl)			; the view below
	ld	(de),a			; is the zone's top
	inc	hl
	inc	hl
	ld	c,(hl)			; C = the first entry
	inc	hl
	ld	b,(hl)			; B = the zone's pages
	or	a
	jr	z,op_close_own
	; The view below shows again; the identity stays dropped.
	and	#(KOS_VIEW_MAX - 1) << 3
	VIEW_RECORD
	ld	de,#KOS_VIEW_PAGES
	add	hl,de
	ex	de,hl			; DE = its pages
	ld	a,b
	jp	op_write
op_close_own:
	ld	a,c			; the image row from the first page
	sub	#KOS_DAT_ENTRIES
	ld	hl,(_kos_dat_running)
	add	a,l
	ld	e,a
	adc	a,h
	sub	e
	ld	d,a			; DE = the program's own pages
	ld	a,b
	VIEW_WRITE
	; The identity rule: the running image when no zone shows a view
	; and the far window shows the program's own pages.
	ld	hl,(_kos_view_tops)
	ld	a,(hl)
	inc	hl
	or	(hl)
	inc	hl
	or	(hl)
	inc	hl
	or	(hl)
	jp	nz,op_done
	ld	hl,(_kos_dat_running)
	ld	(_kos_dat_home),hl
	ld	a,(_kos_far_current)
	or	a
	jp	nz,op_done
	ld	(KOS_DAT_CACHED),hl
	jp	op_done

; ---------------------------------------------------------------------------
; void kos_caller_patch(uint8_t entry, uint8_t count, const uint8_t *pages);
; (kernel/memory/mk2/view.h)
;
; A syscall body's edit of its caller's map: working entries entry ..
; entry + count - 1 (count 1-8) show `pages` when the crossing returns,
; every other entry what the caller had.  The map is the gate's copy
; (kos_gate_image, the caller's map copied there first unless it is
; there), or the running image when the copy equals it, so the identity
; comes back with the program's own pages.  The identity is dropped: the
; gate's return (kos_dat_restore) reloads the bank.
; Entry: A = entry, L = count, the stack: pages (popped here).
; Clobbers: AF, BC, DE, HL.
; ---------------------------------------------------------------------------
_kos_caller_patch::
	pop	de			; the return address
	pop	bc			; BC = pages
	push	de
	ld	h,l
	ld	l,a
	push	hl			; H = count, L = entry
	push	bc
	ld	hl,(kos_gate_saved_image)
	ld	de,#kos_gate_image
	or	a
	sbc	hl,de
	add	hl,de			; Z: the map is the gate's copy already
	jr	z,patch_copied
	ld	bc,#KOS_DAT_ENTRIES
	ldir
patch_copied:
	pop	de			; DE = pages
	pop	bc			; B = count, C = entry
	ld	a,c
	add	a,#<(kos_gate_image - KOS_DAT_ENTRIES)
	ld	l,a
	adc	a,#>(kos_gate_image - KOS_DAT_ENTRIES)
	sub	l
	ld	h,a			; HL = the entry's byte of the copy
	ex	de,hl
	ld	c,b
	ld	b,#0
	ldir
	ld	hl,(_kos_dat_running)
	ld	de,#kos_gate_image
	ld	b,#KOS_DAT_ENTRIES
patch_compare:
	ld	a,(de)
	cp	(hl)
	jr	nz,patch_other
	inc	hl
	inc	de
	djnz	patch_compare
	ld	hl,(_kos_dat_running)
	jr	patch_saved
patch_other:
	ld	hl,#kos_gate_image
patch_saved:
	ld	(kos_gate_saved_image),hl
	xor	a
	ld	(KOS_DAT_CACHED + 1),a
	ret
