; -----------------------------------------------------------------------------
; KonaOS views and executable activations: the Zephyr-80 Mk2 mapping
; operations a program makes without a syscall (architecture 2.7.6).
;
; Every program page-0 image carries the view vector at KOS_VIEW_VECTOR
; (0028h: RST 28h), _kos_view_vector below, which exec copies there
; (kernel/process/exec.c).  It reaches kos_view_entry in common memory,
; which masks interrupts, moves SP onto kos_map_stack, selects the system
; bank and runs kos_map_op in the fixed region: H = the operation, L = a
; view id or an activation cookie (kernel/memory/mk2/view.h).
;
;   H = 1 DATA OPEN, 2 DATA CLOSE, 5 DATA REPLACE (E = the replaced view)
;   H = 3 EXEC ENTER (L = a CODE view), 4 EXEC LEAVE (L = a cookie)
;
; Each operation writes exactly one zone's working entries, ascending,
; each mirror before its OUT, the cached-image identity dropped before
; the first; a refusal changes nothing.  Any other H is EINVAL.
; -----------------------------------------------------------------------------

	.module view_ops_mk2
	.include "hardware.inc"
	.include "memory.inc"
	.include "map_ops.inc"

	.globl _kos_dat_running
	.globl _kos_dat_images
	.globl _kos_event_in_handler
	.globl _process_running_pid

; The view pool (kernel/memory/mk2/view.h struct kos_view, KOS_VIEW_*).
KOS_VIEW_MAX     = 16
KOS_VIEW_SIZE    = 13
KOS_VIEW_PID     = 1
KOS_VIEW_ZONE    = 2
KOS_VIEW_BELOW   = 3
KOS_VIEW_ENTRY   = 5
KOS_VIEW_PAGES   = 7
KOS_VIEW_GEN_MASK = 0x07
KOS_VIEW_CODE    = 0x08
KOS_VIEW_HANDLER = 0x40
KOS_VIEW_OPEN    = 0x80
; The activation pool (view.h struct kos_act): {generation, pid, view,
; below}; a cookie is KOS_ACT_COOKIE | slot << 3 | generation.
KOS_ACT_MAX      = 16
KOS_ACT_SIZE     = 4
KOS_ACT_VIEW     = 2
KOS_ACT_COOKIE   = 0x80
; A zone row (view.h struct kos_zone_state): plan[4], then top[4].
KOS_ZONES_MAX    = 4
KOS_ZONE_ROW     = 8
; abi/kos/xmem.h KOS_VIEW_OP_*, abi/kos/errno.h.
KOS_VIEW_OP_OPEN  = 1
KOS_VIEW_OP_CLOSE = 2
KOS_VIEW_OP_REPLACE = 5
VIEW_EINVAL      = 0x02		; KOS_EINVAL
VIEW_EBUSY       = 0x04		; KOS_EBUSY
VIEW_ENOSPC      = 0x06		; KOS_ENOSPC

; The entry's stack (common): an NMI with the RT handler's
; KOS_RT_STACK_MAX bytes (the body pushes nothing), and two spare words;
; the program's SP is kept just above it.
KOS_MAP_STACK_SIZE = 8

	.ifne	(KOS_DAT_CACHED >> 8) - (KOS_DAT_SYSTEM >> 8)
	.error	1	; view_write steps from KOS_DAT_CACHED to a mirror
	.endif

	.area _CODE

; The three bytes every program page-0 image carries at KOS_VIEW_VECTOR
; (C name kos_view_vector): RST 28h.
_kos_view_vector::
	.db	0xC3			; JP kos_view_entry
	.dw	kos_view_entry

	.area _COMMON

; ---------------------------------------------------------------------------
; kos_view_entry - RST 28h: a view or activation operation.
;
; Entry: the program's context (working bank), any interrupt state;
;        H = the operation, L = the view id or cookie, E = REPLACE's
;        replaced view.
; Exit:  carry clear and HL = 0 (ENTER: HL = the cookie), or carry set,
;        A = the error and nothing changed.  The caller's interrupt state
;        comes back.  Clobbers: AF, BC, DE, HL.
; The body runs in the system bank, where the program stack's address
; shows a system page, so SP moves to common first; the body comes back
; to kos_map_back with HL = the result, D = 00h (done) or FFh (refused,
; E = the error) and BC = the control register's port.  IFF2 is read up
; to three times: on the board an interrupt accepted right after LD A,I
; makes that read report 0.
; ---------------------------------------------------------------------------
kos_view_entry::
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

kos_map_stack::
	.ds	KOS_MAP_STACK_SIZE
kos_map_stack_top::
kos_map_sp:
	.ds	2

	.area _DATA

; The zone rows, one per pid (kernel/memory/mk2/view.h kos_zone_state):
; fixed data, read with no cold set mapped.
_kos_zone_state::
	.ds	KOS_ZONE_ROW * 7	; PROCESS_TABLE_SIZE (tools/mapcheck.py)
_kos_zone_state_end::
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
; The activation pool, one for every process (kernel/memory/mk2/view.h
; kos_acts): a record per invocation of a CODE view.
_kos_acts::
	.ds	KOS_ACT_MAX * KOS_ACT_SIZE
_kos_acts_end::
; The body's scratch (it pushes nothing: the map stack is NMI headroom).
; ENTER: the view record, the cookie; LEAVE: the activation record.
op_s1:
	.ds	2
op_cookie:
	.ds	1

	.area _CODE

; ---------------------------------------------------------------------------
; kos_map_op - a view or activation operation for the running program
; (kos_view_entry).
;
; Entry: H = KOS_VIEW_OP_*, L = a view id ((index << 3) | generation) or,
;        for LEAVE, a cookie; for REPLACE E = the id of the view it
;        replaces; the system bank, interrupts masked, SP on
;        kos_map_stack.
; OPEN pushes a DATA view on its zone's stack and shows its pages; CLOSE
; pops it and shows the view below it, or the program's own pages (its
; image row); REPLACE puts the view in place of its zone's top (closed)
; over the same view below and shows its pages.  ENTER pushes a new
; activation of a CODE view on its zone's stack and shows the view's
; pages; LEAVE pops it and shows the activation below it or the zone's
; own pages.  Each writes exactly the zone's working entries, ascending,
; mirror first, the cached-image identity dropped before the first;
; afterwards the identity is the running image again when no zone has a
; top.
; Exit:  to kos_map_back with HL = 0 (ENTER: the cookie), BC = the
;        control register's port (KOS_DAT_CONTROL_BC); D = 00h, or D = FFh
;        and E = KOS_EINVAL, KOS_EBUSY or KOS_ENOSPC with nothing changed.
;        Clobbers: AF, BC, DE, HL.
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

; A = index << 3 -> DE = the view record, with C as the temporary (HL
; kept).  A, C, F.
	.macro	VIEW_RECORD_DE
	rrca
	rrca
	rrca				; index
	ld	c,a
	add	a,a
	add	a,c			; 3 * index
	add	a,a
	add	a,a			; 12 * index
	add	a,c			; 13 * index
	add	a,#<_kos_views
	ld	e,a
	adc	a,#>_kos_views
	sub	e
	ld	d,a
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

; A = an activation's slot << 3 -> HL = its record + offset.  A, F.
	.macro	ACT_RECORD offset
	rrca
	add	a,#<(_kos_acts + offset)
	ld	l,a
	adc	a,#>(_kos_acts + offset)
	sub	l
	ld	h,a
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
op_write:				; also CLOSE and LEAVE to the one below,
					; and REPLACE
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
	jp	nz,op_exec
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
op_close_view:				; also LEAVE: A = the view's index << 3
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
	; The identity rule: the running image when no zone has a top (no
	; view open, no activation).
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
	ld	(KOS_DAT_CACHED),hl
	jp	op_done

; H - 2: 3 REPLACE, 1 ENTER, 2 LEAVE; anything else is EINVAL.
op_exec:
	ld	a,h
	cp	#KOS_VIEW_OP_REPLACE - KOS_VIEW_OP_CLOSE
	jp	z,op_replace
	dec	h
	jp	z,op_enter
	dec	h
	jp	nz,op_einval
	; LEAVE: L = a live activation of the running process, outside an
	; event handler, on top of its zone.  The activation below it is the
	; zone's top again and the zone shows its view, or the zone's own
	; pages; the record is free.
	ld	c,l			; C = the cookie
	bit	7,l
	jp	z,op_einval		; a view id
	ld	a,l
	and	#(KOS_ACT_MAX - 1) << 3
	ACT_RECORD 0
	ld	a,c
	and	#KOS_VIEW_GEN_MASK
	jp	z,op_einval
	cp	(hl)
	jp	nz,op_einval		; free or another generation
	inc	hl
	ld	a,(_process_running_pid)
	cp	(hl)
	jp	nz,op_einval		; another process's
	ld	(op_s1),hl		; the record's pid byte
	ld	de,(_kos_view_handler)
	ld	a,(de)
	or	a
	jp	nz,op_ebusy		; a handler owns no activation
	inc	hl
	ld	a,(hl)			; the view
	inc	hl
	ld	b,(hl)			; B = the activation below
	and	#(KOS_VIEW_MAX - 1) << 3
	VIEW_RECORD
	inc	hl
	inc	hl			; the zone
	VIEW_TOP
	ld	a,(de)
	cp	c
	jp	nz,op_ebusy		; not the zone's top
	ld	a,b
	ld	(de),a			; the activation below is the top
	ld	de,(op_s1)
	dec	de
	ld	a,(de)
	rlca
	rlca
	rlca
	ld	(de),a			; free: the generation kept in bits 3-5
	inc	hl
	inc	hl
	inc	hl
	ld	c,(hl)			; C = the first entry
	inc	hl
	ld	a,b
	ld	b,(hl)			; B = the zone's pages
	or	a
	jp	z,op_close_own
	and	#(KOS_ACT_MAX - 1) << 3
	ACT_RECORD KOS_ACT_VIEW
	ld	a,(hl)			; the view of the activation below
	and	#(KOS_VIEW_MAX - 1) << 3
	jp	op_close_view

; ENTER: L = a live CODE view of the running process, outside an event
; handler, and a free activation record.  The record takes the next
; generation, the view and the zone's top (below it); its cookie becomes
; the zone's top and the zone shows the view.  A view already on top
; gets another record: every invocation has its own.
op_enter:
	ld	c,l			; C = the view id
	ld	a,l
	cp	#KOS_VIEW_MAX << 3
	jp	nc,op_einval		; a cookie, or past the pool
	and	#(KOS_VIEW_MAX - 1) << 3
	VIEW_RECORD
	ld	a,c
	and	#KOS_VIEW_GEN_MASK
	or	#KOS_VIEW_OPEN | KOS_VIEW_CODE
	cp	(hl)
	jp	nz,op_einval		; not a live CODE view of this generation
	inc	hl
	ld	a,(_process_running_pid)
	cp	(hl)
	jp	nz,op_einval		; another process's
	ld	de,(_kos_view_handler)
	ld	a,(de)
	or	a
	jp	nz,op_ebusy		; no activation inside a handler
	inc	hl			; the zone
	ld	(op_s1),hl
	ld	hl,#_kos_acts
	ld	de,#KOS_ACT_SIZE
	ld	b,#KOS_ACT_MAX
enter_scan:
	ld	a,(hl)
	and	#KOS_VIEW_GEN_MASK
	jr	z,enter_free
	add	hl,de
	djnz	enter_scan
	ld	e,#VIEW_ENOSPC		; every record is live
	jp	op_refuse
enter_free:
	or	(hl)			; the last generation, in bits 3-5
	rrca
	rrca
	rrca
	inc	a
	and	#KOS_VIEW_GEN_MASK
	jr	nz,enter_gen
	inc	a			; 1 follows 7
enter_gen:
	ld	(hl),a
	ld	a,#KOS_ACT_MAX
	sub	b			; the slot
	add	a,a
	add	a,a
	add	a,a
	or	(hl)
	or	#KOS_ACT_COOKIE
	ld	(op_cookie),a
	ld	b,a			; B = the cookie
	inc	hl
	ld	a,(_process_running_pid)
	ld	(hl),a
	inc	hl
	ld	(hl),c			; the view
	inc	hl
	ex	de,hl			; DE = the record's below byte
	ld	hl,(op_s1)
	ld	a,(hl)			; the zone, 1-4
	ld	hl,(_kos_view_tops)
	dec	a
	add	a,l
	ld	l,a
	adc	a,h
	sub	l
	ld	h,a			; HL = the zone's top
	ld	a,(hl)
	ld	(de),a			; below: the zone's top
	ld	(hl),b			; the zone's top: this activation
	ld	hl,(op_s1)
	inc	hl
	inc	hl
	inc	hl
	ld	c,(hl)			; C = the first entry
	inc	hl
	ld	a,(hl)			; A = the zone's pages
	inc	hl
	ex	de,hl			; DE = the view's pages
	VIEW_WRITE
	ld	a,(op_cookie)
	ld	l,a
	ld	h,#0
	ld	d,h
	KOS_DAT_CONTROL_BC
	jp	kos_map_back

; REPLACE: L = the new view, checked as OPEN checks it; E = the replaced
; view, the top of the new view's zone (only the running process's own
; open views are ever a zone's top) and, inside an event handler, one
; the handler opened.  The replaced view is closed, the new one is open
; over the view below it, and the zone's entries are written once from
; the new view's pages.  The identity stays dropped: a view shows.
; Interrupts are masked: the top is written once the compare passes and
; put back by the one refusal that can follow.
op_replace:
	ld	b,e			; B = the replaced view
	ld	a,l
	and	#KOS_VIEW_GEN_MASK
	jp	z,op_einval		; generation 0: no view
	ld	c,l			; C = the new view
	xor	l
	cp	#KOS_VIEW_MAX << 3
	jp	nc,op_einval
	VIEW_RECORD
	ld	a,c
	and	#KOS_VIEW_GEN_MASK
	cp	(hl)
	jp	nz,replace_bad		; not a closed view of this generation
	inc	hl
	ld	a,(_process_running_pid)
	cp	(hl)
	jp	nz,op_einval		; another process's
	inc	hl			; the zone
	VIEW_TOP
	ld	a,(de)
	or	a
	jp	z,op_einval		; the zone shows no view
	cp	b
	jp	nz,op_ebusy		; not the zone's last opened view
	ld	a,c
	ld	(de),a			; the zone's top: the new view
	ld	de,(_kos_view_handler)
	ld	a,(de)
	or	a
	jr	z,replace_old
	set	7,b			; inside a handler (a view id is below 80h)
replace_old:
	ld	a,b
	and	#(KOS_VIEW_MAX - 1) << 3
	VIEW_RECORD_DE			; DE = the replaced view's record
	bit	7,b
	jr	nz,replace_handler
replace_close:
	ld	a,(de)
	and	#KOS_VIEW_GEN_MASK
	ld	(de),a			; the replaced view is closed
	inc	de
	inc	de
	inc	de
	ld	a,(de)			; the view below it
	inc	hl
	ld	(hl),a			; is below the new one
	dec	hl
	dec	hl
	dec	hl
	ld	a,b
	and	#0x80			; inside a handler:
	rrca				; KOS_VIEW_HANDLER
	or	#KOS_VIEW_OPEN
	or	(hl)
	ld	(hl),a			; the new view is open
	ld	de,#KOS_VIEW_ENTRY
	add	hl,de
	ld	c,(hl)			; C = the first entry
	inc	hl
	ld	a,(hl)			; A = the zone's pages
	inc	hl
	ex	de,hl			; DE = the view's pages
	jp	op_write
; Inside a handler the replaced view must be one the handler opened;
; otherwise it is the zone's top again and nothing has changed.
replace_handler:
	ld	a,(de)
	and	#KOS_VIEW_HANDLER
	jr	nz,replace_close
	VIEW_TOP			; HL = the new view's zone byte
	ld	a,b
	and	#0x7F
	ld	(de),a
	jp	op_einval
; The new view's byte is not its live closed generation: EBUSY for an
; open one (a CODE view is always open), EINVAL for the rest.
replace_bad:
	xor	(hl)
	and	#KOS_VIEW_GEN_MASK
	jp	nz,op_einval		; free or another generation
	inc	hl
	ld	a,(_process_running_pid)
	cp	(hl)
	jp	nz,op_einval		; another process's
	jp	op_ebusy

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
