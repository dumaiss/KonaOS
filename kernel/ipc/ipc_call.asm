; -----------------------------------------------------------------------------
; KonaOS channel call: the RST 20h user gate, the fixed dispatcher, nested
; (peer) calls, and the provider's buffer copy and borrow.
;
; A program calls a bound channel with RST 20h and a register message:
;
;   A  = channel handle (bits 0-4 row, bits 5-7 generation)
;   B  = operation (provider-defined)
;   DE, HL = two argument words
;   IX = buffer address (ignored when IY = 0)
;   IY = buffer word (ipc_call.inc: length, forward bit, direction)
;
; The provider is entered as a handler:
;
;   A  = caller identity (pid, or 80h | calling endpoint, 80h for the nucleus)
;   B  = operation, C = the bound object, DE, HL, IY as the caller passed them
;   IX = request token (bits 13-15 request index)
;
; and returns HL = signed result (negative = -errno) and DE, BC = reply
; words.  The client gets them with carry clear.  A structural refusal (the
; call never reached the provider) returns carry set and A = errno.  The
; client's IX, IY, SP, mapping and IFF survive the call; alternate BC does
; not.
;
; Mapping rules:
; - The user crossing selects the system bank and writes no DAT entry:
;   page zero is never lent.  The provider's CODE and DATA pages are mapped
;   through the registered comparing writers (sr_map_code, sr_map_data5,
;   sr_map_data6), so a provider that is already mapped costs no entry
;   write, and windows 3-6 are not restored after a user call: at depth 0
;   they hold whatever the last activation left.
; - A peer call restores the caller's windows 3-6 afterwards through the
;   same writers.
; - A copy borrows one data window per caller page and restores it.
; No routine here contains a DAT entry OUT of its own, so the IRQ writer
; keys (ipc_irq_writer_keys) already cover every entry write it causes.
;
; Tables: ipc_ep, ipc_chan, ipc_desc and ipc_owner are addressed with 8-bit
; offset arithmetic, so the placement must keep each of them inside one
; 256-byte page (the linked-table rule view_core.inc's SR_FRAME uses).
; -----------------------------------------------------------------------------

	.module ipc_call
	.include "hardware.inc"
	.include "memory.inc"
	.include "map_ops.inc"
	.include "kernel/runtime/fastcopy.inc"
	.include "kernel/ipc/ipc_call.inc"

	.globl kos_call_entry, kos_call_selected, kos_call_exit
	.globl _kos_rst20_vector
	.globl ipc_user_call, ipc_call_return, ipc_capture_user
	.globl ipc_admit, ipc_retire, ipc_dispatch_user, ipc_enter
	.globl kos_ipc_peer, kos_ipc_nucleus, ipc_capture_peer, ipc_token
	.globl kos_copy_in, kos_copy_out, ipc_copy, ipc_copy_move
	.globl ipc_call_begin, ipc_call_end
	.globl ipc_ep, ipc_chan, ipc_desc, ipc_owner, ipc_tables_end
	.globl _ipc_ep, _ipc_chan, _ipc_core_init
	.globl _kos_ipc_call, _kos_ipc_call_pages, _kos_map_code
	.globl _kos_copy_in, _kos_copy_out, _ipc_request_slot
	.globl _kos_map_data5, _kos_map_data6, kos_c_enter, kos_c_leave
	.globl _ipc_owner, _ipc_depth
	.globl ipc_depth, ipc_prepared
	.globl kos_gate_saved_a, kos_gate_saved_iff, kos_gate_saved_context
	.globl kos_gate_saved_sp, kos_gate_stack_top, kos_gate_exit_tail
	.globl kos_gate_result_hl, kos_gate_result_a, kos_gate_result_c
	.globl kos_driver_stack_top, __kos_mode_fault
	.globl _process_running_pid, _ipc_irq_active
	.globl _kos_borrow, _kos_borrow_release
	.globl _ipc_bulk_owner, _ipc_bulk_unmap
	.globl sr_map_code, sr_map_data5, sr_map_data6

; ---- page zero: the RST 20h vector --------------------------------------------

	.area _PAGE_ZERO_CALL (ABS)
	.org 0x0020
; ----------------------------------------------------------------------
; Routine: _kos_rst20_vector
; Purpose:
;   Fixed-address RST 20h vector forwarding to the common channel gate.
; Entry:
;   PC = 0020h after RST 20h; the caller's return PC is on its stack; the
;   register message is live.
; Exit:
;   Tail JP to kos_call_entry.
; Clobbers:
;   Nothing.
; Stack / Mapping / Interrupts:
;   No push; page zero and common are visible; no DI/EI.
; ----------------------------------------------------------------------
_kos_rst20_vector::
	jp	kos_call_entry
_kos_rst20_end::

	.ifgt (_kos_rst20_end - _kos_rst20_vector) - 3
	.error 1	; RST 20h vector must be exactly three bytes
	.endif

; ---- common: the crossing -------------------------------------------------------

	.area _COMMON

; ----------------------------------------------------------------------
; Routine: kos_call_entry
; Purpose:
;   RST 20h user gate: cross into the system bank without lending page
;   zero and continue in the fixed dispatcher.
; Entry:
;   Working bank, RST-pushed return PC on the caller stack, register
;   message as in the file header.
; Exit:
;   Jumps to ipc_user_call in the system bank with IRQs masked and SP on
;   the common gate stack; the message registers are unchanged.  A caller
;   in the system bank takes the common fatal path.
; Clobbers:
;   AF, alternate BC.
; Stack:
;   Nothing is pushed on the caller stack.  SP moves to the common gate
;   stack before the bank select, so an NMI at any instruction pushes onto
;   memory present in the bank in force.
; Mapping:
;   One control write (system select).  No DAT entry write; system entry 0
;   keeps the system page zero.
; Interrupts:
;   IFF2 is sampled up to three times (an IRQ accepted right after LD A,I
;   makes that read report 0), then DI.  The sample goes to
;   kos_gate_saved_iff for the provider and the exit.
; Implementation walkthrough:
;   1. Save A (the channel) and sample IFF before anything else changes;
;      an IRQ before the DI sees no transition state.
;   2. Fault a system-bank caller, then record the caller's identity (its
;      working page 0, which event delivery reads) and its SP.
;   3. Move SP to the common gate stack, then select the system bank,
;      control mirror first.  The fixed dispatcher takes over from there.
; ----------------------------------------------------------------------
kos_call_entry::
	; Phase 1: save the channel and sample IFF before any state changes.
	ld	(kos_gate_saved_a),a
	ld	a,i
	jp	pe,100$
	ld	a,i
	jp	pe,100$
	ld	a,i
100$:
	di
	ld	a,#0
	jp	po,101$
	inc	a
101$:
	ld	(kos_gate_saved_iff),a
	; Phase 2: only a working-bank caller crosses; record who and where.
	ld	a,(KOS_DAT_CONTROL)
	rra				; carry = working bank
	jp	nc,__kos_mode_fault
	ld	a,(KOS_DAT_WORKING)
	ld	(kos_gate_saved_context),a
	ld	(kos_gate_saved_sp),sp
	; Phase 3: SP into common before the select, mirror before the OUT.
	ld	sp,#kos_gate_stack_top
	exx
	ld	a,#KOS_DAT_CTL_SYSTEM
	KOS_DAT_SELECT			; mirror first, then the OUT
kos_call_selected::			; marker: the system bank is selected
	jp	ipc_user_call

; ----------------------------------------------------------------------
; Routine: kos_call_exit
; Purpose:
;   Select the caller's working bank and leave through the shared gate
;   exit tail.
; Entry:
;   From ipc_call_return: system bank, IRQs masked, SP on the common gate
;   stack, results in kos_gate_result_*, DE/BC = reply words, IX/IY the
;   client's.
; Exit:
;   kos_gate_exit_tail returns to the caller with its SP and IFF.
; Clobbers:
;   AF, alternate BC.
; Stack:
;   Common gate stack across the select.
; Mapping:
;   One control write (working select).  No entry write: the call changed
;   neither entry 0 nor the working bank.
; Interrupts:
;   Masked; the tail restores the caller's IFF.
; ----------------------------------------------------------------------
kos_call_exit::
	exx
	ld	a,#KOS_DAT_CTL_WORKING
	KOS_DAT_SELECT
	exx
	jp	kos_gate_exit_tail

; ---- fixed: the dispatcher --------------------------------------------------------

	.area _CODE

ipc_call_begin::

; ----------------------------------------------------------------------
; Routine: ipc_user_call
; Purpose:
;   Validate the channel handle, capture the buffer and dispatch a user
;   call.
; Entry:
;   From kos_call_entry: system bank, IRQs masked, alternate set swapped,
;   (kos_gate_saved_a) = handle, message registers live, depth 0.
; Exit:
;   To ipc_dispatch_user, or to ipc_call_return with carry and EINVAL.
; Clobbers:
;   AF, C (the channel's object), alternate set swapped back.
; Stack:
;   Moves SP to the fixed driver stack.
; Mapping / Interrupts:
;   No DAT write; masked.
; Implementation walkthrough:
;   1. Restore the main register set and move to the driver stack.
;   2. Three compares validate the handle: row < IPC_CH_ROWS, tag equals
;      the handle (row and generation), owner equals the running pid.  A
;      free row (owner FFh) fails the owner compare whatever its tag, so a
;      stale, foreign or released handle never reaches a provider.
;   3. Take the endpoint and object from the row, then capture the buffer
;      into slot 0 or record "no buffer".
; ----------------------------------------------------------------------
ipc_user_call::
	; Phase 1: main registers back; the driver stack is idle at depth 0.
	exx
	ld	sp,#kos_driver_stack_top
	push	hl
	push	de
	; Phase 2: the handle's row, tag and owner.
	ld	a,(kos_gate_saved_a)
	ld	e,a
	and	#IPC_CH_ROW_MASK
	cp	#IPC_CH_ROWS
	jr	nc,uc_bad
	add	a,a
	add	a,a
	add	a,#<ipc_chan
	ld	l,a
	ld	h,#>ipc_chan
	ld	a,e
	cp	(hl)			; tag: row and generation
	jr	nz,uc_bad
	inc	l
	ld	a,(_process_running_pid)
	cp	(hl)			; owner (FFh = free)
	jr	nz,uc_bad
	; Phase 3: endpoint and object from the row; then the buffer.
	inc	l
	ld	a,(hl)
	and	#IPC_CH_ENDPOINT_MASK
	ld	(ipc_target),a
	inc	l
	ld	c,(hl)			; C = object
	push	iy
	pop	hl
	ld	a,h
	or	l
	jr	z,uc_none
	call	ipc_capture_user
	jr	c,uc_refuse
	pop	de
	pop	hl
	jp	ipc_dispatch_user
uc_none:
	ld	(ipc_desc + IPC_SLOT_LENGTH),hl	; slot 0: no buffer
	pop	de
	pop	hl
	jp	ipc_dispatch_user
uc_bad:
	ld	a,#IPC_EINVAL
uc_refuse:
	pop	de
	pop	hl
	scf
	; fall through to ipc_call_return

; ----------------------------------------------------------------------
; Routine: ipc_call_return
; Purpose:
;   Publish a user call's result for the gate exit.
; Entry:
;   System bank, IRQs masked, depth 0.  Carry set: A = errno.  Carry
;   clear: HL = result, DE and BC = reply words.
; Exit:
;   To kos_call_exit with SP on the common gate stack.
; Clobbers:
;   AF.  BC, DE, HL and IX/IY are kept for the tail.
; Stack:
;   Abandons the driver stack: SP = the common gate stack top, where the
;   gate keeps nothing (the caller's SP is in kos_gate_saved_sp).
; Mapping:
;   None; windows 3-6 keep the provider's pages.
; Interrupts:
;   Masked on entry and exit.
; ----------------------------------------------------------------------
ipc_call_return::
	ld	(kos_gate_result_hl),hl
	ld	(kos_gate_result_a),a
	ld	a,#0
	rla
	ld	(kos_gate_result_c),a
	ld	sp,#kos_gate_stack_top
	jp	kos_call_exit

; ----------------------------------------------------------------------
; Routine: ipc_capture_user
; Purpose:
;   Validate one user buffer and record descriptor slot 0 with the two
;   physical pages it can touch.
; Entry:
;   IX = buffer address, HL = buffer word (nonzero).  Masked; the working
;   mirror holds the caller's map.
; Exit:
;   Carry clear: slot 0 = address, length, direction, page of the
;   address's logical page and of the next one.  Carry set: A = EINVAL
;   (forward bit, no direction, length 0 or above 4096, address below
;   0100h, end above E000h or wrapping).  A refusal can leave slot 0
;   partly written; slot 0 is not live at depth 0.
; Clobbers:
;   AF, DE, HL.  BC preserved.
; Stack:
;   Two bytes (IX copy).
; Mapping:
;   None; reads the working mirror.
; Interrupts:
;   Masked; no change.
; Implementation walkthrough:
;   1. Direction from bits 14-15; the forward bit is refused (only a
;      provider may name its own request).
;   2. Length from bits 0-12: 1-4096.
;   3. Range: address at least 0100h (page zero's vectors are never lent),
;      end (exclusive) at most E000h without wrapping, so common is never
;      a buffer.
;   4. Pages: the working mirror's entries for the address's logical page
;      and the next.  The end bound keeps the next entry below 15.
; ----------------------------------------------------------------------
ipc_capture_user::
	; Phase 1: direction; no forward from a user.
	ld	a,h
	bit	IPC_BUF_FORWARD_BIT,a
	jr	nz,cu_bad		; a user cannot forward
	rlca
	rlca
	and	#3
	jr	z,cu_bad		; no direction
	ld	(ipc_desc + IPC_SLOT_DIR),a
	; Phase 2: length 1-4096.
	ld	a,h
	and	#IPC_BUF_LENGTH_HIGH_MASK
	ld	h,a
	or	l
	jr	z,cu_bad		; length 0
	ld	de,#IPC_BUF_MAX + 1
	or	a
	sbc	hl,de
	jr	nc,cu_bad		; length above 4096
	add	hl,de
	ld	(ipc_desc + IPC_SLOT_LENGTH),hl
	; Phase 3: 0100h <= address, end <= E000h, no wrap.
	push	ix
	pop	de
	ld	a,d
	cp	#IPC_USER_LOW_PAGE
	jr	c,cu_bad		; below 0100h
	add	hl,de			; end, exclusive
	jr	c,cu_bad
	ld	a,h
	cp	#IPC_USER_END_HIGH
	jr	c,cu_ok
	jr	nz,cu_bad
	ld	a,l
	or	a
	jr	nz,cu_bad		; end above E000h
cu_ok:
	; Phase 4: the two physical pages from the working mirror.
	ld	(ipc_desc + IPC_SLOT_ADDR),de
	ld	a,d
	rlca
	rlca
	rlca
	and	#7
	add	a,#<KOS_DAT_WORKING
	ld	e,a
	ld	d,#>KOS_DAT_WORKING
	ld	a,(de)
	ld	(ipc_desc + IPC_SLOT_PAGE0),a
	inc	e			; entry 15 is common: a buffer ends below it
	ld	a,(de)
	ld	(ipc_desc + IPC_SLOT_PAGE1),a
	or	a
	ret
cu_bad:
	ld	a,#IPC_EINVAL
	scf
	ret

; ----------------------------------------------------------------------
; Routine: ipc_admit
; Purpose:
;   Admit a request to an endpoint and map the provider: the admission
;   shared by user and peer calls.
; Entry:
;   (ipc_target) = endpoint index; system bank; IRQs masked; SP in fixed
;   or common memory.
; Exit:
;   Carry clear: HL = provider entry; the endpoint's busy count, owner of
;   the new request (ipc_owner[old depth]) and depth + 1 are published;
;   CODE and declared DATA pages are mapped.
;   Carry set: A = ENODEV (index beyond the table or empty row), EBUSY
;   (busy and not reentrant) or ENOSPC (depth full); nothing is published
;   or mapped.
; Clobbers:
;   AF, BC, DE, HL.
; Stack:
;   The writers' return words on the caller's stack.
; Interrupts:
;   Masked throughout; no change.
; Mapping:
;   Only through sr_map_code, sr_map_data5 and sr_map_data6, which write a
;   mirror first and OUT only a page that differs.
; Implementation walkthrough:
;   1. Refuse before any write: absent endpoint, busy endpoint, full depth.
;   2. Publish busy + 1, the request's owner and depth + 1, so an IRQ
;      that interrupts the mapping sees a consistent request chain.
;   3. Map CODE (pair), then each declared DATA page.  An undeclared
;      window keeps whatever it holds.
; ----------------------------------------------------------------------
ipc_admit::
	; Phase 1: refusals, in the order absent, busy, depth.
	ld	a,(ipc_target)
	cp	#IPC_EP_ROWS
	jr	nc,ad_absent
	add	a,a
	add	a,a
	add	a,a
	add	a,#<ipc_ep
	ld	l,a
	ld	h,#>ipc_ep
	ld	a,(hl)
	or	a
	jr	z,ad_absent		; empty row: no CODE page
	ld	a,l
	add	a,#IPC_EP_BUSY
	ld	l,a
	ld	a,(hl)
	or	a
	jr	z,ad_free
	dec	l			; IPC_EP_FLAGS
	bit	IPC_EP_REENTRANT_BIT,(hl)
	jr	z,ad_busy
	inc	l
ad_free:
	ld	a,(ipc_depth)
	cp	#IPC_MAX_DEPTH
	jr	nc,ad_full
	; Phase 2: publish the request.
	inc	(hl)			; busy (a reentrant row counts)
	ld	e,a
	inc	a
	ld	(ipc_depth),a
	ld	a,e
	add	a,#<ipc_owner
	ld	e,a
	ld	d,#>ipc_owner
	ld	a,(ipc_target)
	ld	(de),a			; owner[old depth] = endpoint
	; Phase 3: map the provider through the comparing writers.
	ld	a,l
	sub	#IPC_EP_BUSY
	ld	l,a
	ld	e,(hl)
	inc	l
	ld	d,(hl)
	inc	l
	push	hl
	call	sr_map_code
	pop	hl
	ld	e,(hl)
	inc	l
	ld	a,e
	or	a
	jr	z,ad_no5
	push	hl
	call	sr_map_data5
	pop	hl
ad_no5:
	ld	e,(hl)
	inc	l
	ld	a,e
	or	a
	jr	z,ad_no6
	push	hl
	call	sr_map_data6
	pop	hl
ad_no6:
	ld	a,(hl)
	inc	l
	ld	h,(hl)
	ld	l,a
	or	a			; carry clear
	ret
ad_absent:
	ld	a,#IPC_ENODEV
	scf
	ret
ad_busy:
	ld	a,#IPC_EBUSY
	scf
	ret
ad_full:
	ld	a,#IPC_ENOSPC
	scf
	ret

; ----------------------------------------------------------------------
; Routine: ipc_retire
; Purpose:
;   Undo ipc_admit's publication after the provider returned.
; Entry:
;   IRQs masked, depth >= 1.
; Exit:
;   Depth - 1; the busy count of the endpoint that owned the request - 1;
;   the returning request's font span is closed and any borrow still
;   recorded for that request is forgotten. Outer spans and borrows survive.
; Clobbers:
;   AF. BC, DE, HL, IX and IY preserved.
; Stack:
;   Two bytes. Closing a span adds eight bytes plus the unmap call.
; Mapping:
;   Restore system entry 0 if the retiring request held a font span.
;   The caller restores or keeps windows 3-6.
; Interrupts:
;   Masked throughout.
; Implementation walkthrough:
;   1. Close the font span while the request still owns its live depth.
;   2. Retire the depth, forget its data borrow and decrement its owner's
;      busy count. The outer request keeps its ownership and mapping.
; ----------------------------------------------------------------------
ipc_retire::
	; Phase 1: a span can only be closed by its owning live request.
	push	hl
	ld	hl,#ipc_depth
	ld	a,(_ipc_bulk_owner)
	dec	a
	cp	(hl)
	jr	z,rt_close_span
rt_depth:
	; Phase 2: retire the request and forget only its own borrow.
	dec	(hl)
	ld	a,(_ipc_borrow_window)
	or	a
	jr	nz,rt_borrow		; out of line: most requests never borrow
rt_kept:
	ld	a,(hl)
	add	a,#<ipc_owner
	ld	l,a
	ld	h,#>ipc_owner
	ld	a,(hl)			; the endpoint that owned the request
	add	a,a
	add	a,a
	add	a,a
	add	a,#<ipc_ep + IPC_EP_BUSY
	ld	l,a
	ld	h,#>ipc_ep
	dec	(hl)
	pop	hl
	ret
rt_borrow:
	ld	a,(_ipc_borrow_index)
	cp	(hl)
	jr	nz,rt_kept		; the borrow belongs to an outer request
	xor	a
	ld	(_ipc_borrow_window),a	; the request that borrowed returned
	jr	rt_kept
rt_close_span:
	push	bc
	push	de
	push	ix
	push	iy
	call	_ipc_bulk_unmap
	pop	iy
	pop	ix
	pop	de
	pop	bc
	ld	hl,#ipc_depth
	jr	rt_depth

; ----------------------------------------------------------------------
; Routine: ipc_dispatch_user
; Purpose:
;   Admit the endpoint, run the provider with the caller's IFF and return
;   to the user without restoring windows 3-6.
; Entry:
;   From ipc_user_call: B, C, DE, HL message; IX/IY the client's; masked;
;   driver stack; slot 0 captured.
; Exit:
;   To ipc_call_return with the provider's HL, DE, BC and carry clear, or
;   with carry and the admission's errno.
; Clobbers:
;   Whatever the provider clobbers, except IX (restored) and IY (the
;   provider preserves it).
; Stack:
;   The provider runs on the fixed driver stack.
; Mapping:
;   ipc_admit maps the provider.  Nothing is restored afterwards: the next
;   activation compares mirrors again.
; Interrupts:
;   The provider runs with the caller's IFF; retire runs masked.
; Implementation walkthrough:
;   1. Save the message across admission (it clobbers BC, DE, HL) and
;      admit; a refusal returns with nothing published.
;   2. Restore the caller's IFF, load A = caller pid and IX = token 0
;      (request 0, slot 0), saving the client's IX, and call the handler.
;   3. Mask, restore the client's IX, retire and publish the reply.
; ----------------------------------------------------------------------
ipc_dispatch_user::
	; Phase 1: admit and map.
	push	hl
	push	de
	push	bc
	call	ipc_admit
	jr	c,du_refuse
	ld	(ipc_entry),hl
	; Phase 2: run the handler under the caller's IFF.
	ld	a,(kos_gate_saved_iff)
	or	a
	jr	z,du_masked
	ei
du_masked:
	ld	a,(_process_running_pid)
	pop	bc
	pop	de
	pop	hl
	push	ix			; the client's IX
	ld	ix,#0			; token: request 0
	call	ipc_enter
	; Phase 3: mask, retire, reply.
	di
	pop	ix
	call	ipc_retire
	or	a
	jp	ipc_call_return
du_refuse:
	pop	bc
	pop	de
	pop	hl
	scf
	jp	ipc_call_return

; ----------------------------------------------------------------------
; Routine: ipc_enter
; Purpose:
;   Call the admitted handler through (ipc_entry).
; Entry:
;   Handler registers loaded; (ipc_entry) = the admitted handler.
; Exit:
;   The handler's registers and carry.
; Clobbers:
;   As the handler; HL reaches it unchanged.
; Stack:
;   The CALL's return word, then the handler's use, on the caller's stack.
; Mapping:
;   None; the provider is already mapped.
; Interrupts:
;   As the caller set them (the caller's IFF).
; ----------------------------------------------------------------------
ipc_enter::
	push	hl
	ld	hl,(ipc_entry)
	ex	(sp),hl
	ret

; ----------------------------------------------------------------------
; Routine: kos_ipc_nucleus
; Purpose:
;   Trusted nucleus peer call whose buffer is a prepared slot image naming
;   physical pages, so a provider can fill memory that is not mapped (a
;   child's pages while exec loads it).
; Entry:
;   As kos_ipc_peer, except IX = address of a prepared slot image
;   (IPC_SLOT_IMAGE bytes: address, length, direction, page0, page1; the
;   pages back the address's logical page and the next).  IY is not used
;   for capture; the callee receives it unchanged, so the caller passes
;   the buffer word that describes the image.
; Exit:
;   As kos_ipc_peer.  Carry set with EINVAL for a length outside 1-4096,
;   no direction, or a call above depth 0 (only a nucleus body, at depth
;   0, may name pages); EBUSY inside an IRQ.  IX restored.
; Clobbers:
;   AF.
; Stack / Mapping / Interrupts:
;   As kos_ipc_peer.
; Notes:
;   Not in the driver callback table: providers cannot name pages.  The
;   image pointer passes to kos_ipc_peer in ipc_prepared, which the peer
;   consumes under DI; an IRQ handler's peer call is refused before it
;   reads the cell.
; ----------------------------------------------------------------------
kos_ipc_nucleus::
	push	af
	ld	a,(_ipc_irq_active)
	or	a
	jr	nz,nu_busy
	ld	a,(ipc_depth)
	or	a
	jr	nz,nu_bad		; not a nucleus body at depth 0
	ld	a,IPC_SLOT_DIR(ix)
	dec	a
	cp	#IPC_DIR_INOUT
	jr	nc,nu_bad		; direction 0 or above INOUT
	ld	a,IPC_SLOT_LENGTH(ix)
	sub	#1
	ld	a,IPC_SLOT_LENGTH + 1(ix)
	sbc	a,#0			; high byte of length - 1 (FFh for 0)
	cp	#>IPC_BUF_MAX
	jr	nc,nu_bad		; length - 1 above 0FFFh
	ld	(ipc_prepared),ix
	pop	af
	jp	kos_ipc_peer
nu_bad:
	pop	af
	ld	a,#IPC_EINVAL
	scf
	ret
nu_busy:
	pop	af
	ld	a,#IPC_EBUSY
	scf
	ret

; ----------------------------------------------------------------------
; Routine: kos_ipc_peer
; Purpose:
;   Nested call from a provider, or from the nucleus, to an endpoint.
; Entry:
;   A = endpoint index, B = op, C = object, DE/HL args, IY = buffer word,
;   IX = buffer address in the caller's system map, or with the forward
;   bit the caller's own request token plus an offset in bits 0-12.
;   System bank, any IFF.  SP in fixed or common memory; at depth 0 (a
;   nucleus caller) SP must not be on the driver stack, which the call
;   takes over from its top.
; Exit:
;   Carry clear: HL, DE, BC from the callee; the caller's windows 3-6
;   restored.  Carry set: A = errno: EBUSY (in an IRQ, or the endpoint is
;   busy: nothing happened, retry is safe), ENOSPC (depth), EINVAL
;   (buffer), ENODEV (absent endpoint); nothing changed.
;   The callee gets A = 80h | calling endpoint (80h from the nucleus) and
;   IX = its own request token.
; Clobbers:
;   AF.  IX and IY preserved.
; Stack:
;   A 14-byte frame plus the callee's use.  At depth 0 (a nucleus caller
;   on the gate stack) the call runs on the fixed driver stack and returns
;   on the caller's SP; only the CALL's return and the endpoint word are
;   left on the caller's stack meanwhile.
; Mapping:
;   Saves mirrors 3-6, maps the callee through the comparing writers and
;   restores the saved pages the same way (no write when caller and callee
;   share pages).
; Interrupts:
;   Masked while admitting, mapping and restoring; the callee runs with
;   the caller's IFF.
; Implementation walkthrough:
;   1. Refuse inside an IRQ before touching any shared cell: the endpoint
;      stays on the stack until masked, so a refused handler call cannot
;      overwrite an interrupted call's target.
;   2. At depth 0 move to the driver stack (the gate stack is 384 B and
;      providers expect the 512 B driver stack); nested calls already run
;      there.
;   3. Sample IFF, mask, push the frame (IFF, message, windows 3-6) and
;      publish the target.
;   4. Check the depth before writing slot[depth]; fill it from the
;      forward or direct capture, or "no buffer".  At depth 0 only, a
;      prepared image left by kos_ipc_nucleus fills slot 0 and its
;      pointer is cleared; nested calls never read that cell.
;   5. Compute the callee's token and identity, admit and map it, run it
;      with the caller's IFF and IX = token, restoring the caller's IX.
;   6. Mask, retire, restore windows 3-6 from the frame, drop the frame
;      and return the reply with the caller's IFF.  Refusals after step 3
;      unwind only the frame: nothing was published or mapped.
; ----------------------------------------------------------------------
kos_ipc_peer::
	; Phase 1: IRQ refusal; the endpoint is only on the stack so far.
	push	af
	ld	a,(_ipc_irq_active)
	or	a
	jr	nz,pe_in_irq
	; Phase 2: a depth-0 caller moves to the driver stack.
	ld	a,(ipc_depth)
	or	a
	jr	nz,pe_nested
	pop	af
	ld	(ipc_peer_sp),sp
	ld	sp,#kos_driver_stack_top
kos_ipc_peer_switched::			; still the caller's IFF: an IRQ here
	call	pe_switched		; pushes onto the idle driver stack
	ld	sp,(ipc_peer_sp)
	ret
pe_in_irq:
	pop	af
	ld	a,#IPC_EBUSY
	scf
	ret
pe_switched:
	push	af
pe_nested:
	; Phase 3: sample IFF, mask, build the frame.
	ld	a,i
	jp	pe,100$
	ld	a,i
	jp	pe,100$
	ld	a,i
100$:
	di
	push	af			; F bit 2 (P/V) = caller IFF       SP+10
	push	hl			;                                    SP+8
	push	de			;                                    SP+6
	push	bc			;                                    SP+4
	ld	hl,(KOS_DAT_SYSTEM + 5)
	push	hl			; caller pages 5, 6                  SP+2
	ld	hl,(KOS_DAT_SYSTEM + 3)
	push	hl			; caller pages 3, 4                  SP+0
	ld	hl,#13
	add	hl,sp
	ld	a,(hl)			; the endpoint, pushed at entry      SP+13
	ld	(ipc_target),a
	; Phase 4: depth check first, then slot[depth].  Only depth 0 can
	; carry a kos_ipc_nucleus image; nested calls skip the cell.
	ld	a,(ipc_depth)
	or	a
	jp	z,pe_first
	cp	#IPC_MAX_DEPTH
	jp	nc,pe_full
	add	a,a
	add	a,a
	add	a,a
	add	a,#<ipc_desc
	ld	e,a
	ld	d,#>ipc_desc		; DE = slot[depth]
pe_capture:
	push	iy
	pop	hl
	ld	a,h
	or	l
	jr	nz,pe_buffer
	inc	e
	inc	e
	ld	(de),a
	inc	e
	ld	(de),a			; length 0: no buffer
	jr	pe_admit
pe_buffer:
	call	ipc_capture_peer
	jp	c,pe_refuse
pe_admit:
	; Phase 5: token, identity, admission, the callee.
	ld	a,(ipc_depth)		; the callee's request index
	rrca
	rrca
	rrca
	ld	(pe_token + 1),a	; token = index << 13
	xor	a
	ld	(pe_token),a
	ld	a,(ipc_depth)
	or	a
	ld	a,#IPC_CALLER_PROVIDER	; depth 0: the nucleus
	jr	z,pe_ident
	ld	a,(ipc_depth)
	add	a,#<ipc_owner - 1
	ld	l,a
	ld	h,#>ipc_owner
	ld	a,(hl)			; owner[depth - 1]: the calling endpoint
	or	#IPC_CALLER_PROVIDER
pe_ident:
	ld	(pe_caller),a
	call	ipc_admit
	jr	c,pe_refuse
	ld	(ipc_entry),hl
	ld	hl,#10
	add	hl,sp
	bit	2,(hl)			; saved P/V: caller IFF
	jr	z,pe_call_masked
	ei
pe_call_masked:
	ld	hl,#4
	add	hl,sp
	ld	c,(hl)
	inc	hl
	ld	b,(hl)
	inc	hl
	ld	e,(hl)
	inc	hl
	ld	d,(hl)
	inc	hl
	ld	a,(hl)
	inc	hl
	ld	h,(hl)
	ld	l,a
	ld	a,(pe_caller)
	push	ix			; the caller's IX
	ld	ix,(pe_token)
	call	ipc_enter
	; Phase 6: mask, retire, restore the caller's windows, reply.
	di
	pop	ix
	call	ipc_retire
	ld	(pe_hl),hl
	ld	(pe_de),de
	ld	(pe_bc),bc
	pop	de			; caller pages 3, 4
	call	sr_map_code
	pop	de			; caller pages 5 (E), 6 (D)
	push	de
	call	sr_map_data5
	pop	de
	ld	e,d
	call	sr_map_data6
	pop	bc
	pop	de
	pop	hl			; the saved message, discarded
	pop	af			; caller IFF in P/V
	inc	sp
	inc	sp			; the endpoint word
	ld	hl,(pe_hl)
	ld	de,(pe_de)
	ld	bc,(pe_bc)
	jp	po,pe_ret_masked
	ei
pe_ret_masked:
	or	a
	ret
pe_first:
	; Depth 0: slot 0, from a prepared image when kos_ipc_nucleus left one.
	ld	de,#ipc_desc
	ld	hl,(ipc_prepared)
	ld	a,h
	or	l
	jp	z,pe_capture
	ld	bc,#0
	ld	(ipc_prepared),bc	; consumed
	ld	c,#IPC_SLOT_IMAGE
	ldir				; the prepared image
	jp	pe_admit
pe_full:
	ld	a,#IPC_ENOSPC
pe_refuse:
	; Nothing was published or mapped: drop the frame, restore IFF.
	ld	(pe_err),a
	ld	hl,#10
	add	hl,sp
	ld	sp,hl
	pop	af
	inc	sp
	inc	sp
	jp	po,pe_ref_masked
	ei
pe_ref_masked:
	ld	a,(pe_err)
	scf
	ret

; ----------------------------------------------------------------------
; Routine: ipc_capture_peer
; Purpose:
;   Record slot[depth] for a nested call: a sub-range of the caller's own
;   request (forward) or a range of the caller's system map (direct).
; Entry:
;   DE = slot address, HL = buffer word (nonzero), IX = address (direct)
;   or the caller's own token plus an offset (forward).  Masked.
; Exit:
;   Carry clear: slot written.  Carry set: A = EINVAL (no direction, length
;   0 or above 4096, a wrapping range, a token that is not the caller's
;   live request, a direction the ancestor did not grant, a range beyond
;   the ancestor); the slot is unchanged.
; Clobbers:
;   AF, BC, DE, HL.
; Stack:
;   Four bytes (the IX copy and ipc_token's save).
; Mapping:
;   None; a direct range reads the system mirror.
; Interrupts:
;   Masked; no change.
; Implementation walkthrough:
;   1. Direction from bits 14-15 and length 1-4096 from bits 0-12, as for
;      a user buffer.
;   2. Direct (forward bit clear): the range must not wrap; the pages are
;      the system mirror's entries for the address's logical page and the
;      next, since the caller is a provider or the nucleus in the system
;      bank.
;   3. Forward (bit set): IX bits 13-15 name the request, bits 0-12 the
;      offset.  ipc_token admits only a live request of the endpoint
;      running now.  The direction must be a subset of the ancestor's, and
;      offset + length must fit in the ancestor's length.
;   4. Forward pages come from the ancestor's slot, never from the current
;      map, so a provider can neither widen access nor point at memory the
;      user did not pass.  A sub-range starting in the ancestor's first
;      logical page keeps both ancestor pages.  One starting in the second
;      logical page lies wholly in it: ancestor length is 4096 B at most,
;      so the range ends before a third page.  Both fields then take the
;      ancestor's page1.
;   5. Store address, length, direction and both pages in the slot; only
;      this phase writes the slot, so a refusal leaves it unchanged.
; ----------------------------------------------------------------------
ipc_capture_peer::
	; Phase 1: direction and length.
	ld	(pc_slot),de
	ld	a,h
	rlca
	rlca
	and	#3
	jp	z,cp_bad		; no direction
	ld	(pc_dir),a
	ld	a,h
	and	#IPC_BUF_LENGTH_HIGH_MASK
	ld	b,a
	ld	c,l			; BC = length
	or	c
	jp	z,cp_bad
	ld	a,b
	cp	#>IPC_BUF_MAX
	jr	c,cp_len_ok
	jp	nz,cp_bad
	ld	a,c
	or	a
	jp	nz,cp_bad		; above 4096
cp_len_ok:
	bit	IPC_BUF_FORWARD_BIT,h
	jr	nz,cp_forward
	; Phase 2: direct, a range of the caller's system map.
	push	ix
	pop	de			; DE = address
	ld	h,d
	ld	l,e
	add	hl,bc
	jp	c,cp_bad		; wraps
	ld	a,d
	rlca
	rlca
	rlca
	and	#7
	add	a,#<KOS_DAT_SYSTEM
	ld	l,a
	ld	h,#>KOS_DAT_SYSTEM
	ld	a,(hl)
	ld	(pc_p0),a
	inc	l
	ld	a,(hl)
	ld	(pc_p1),a
	jr	cp_store
cp_forward:
	; Phase 3: forward; IX names one of the caller's own live requests.
	call	ipc_token
	jp	c,cp_bad
	ld	(pc_anc),hl
	ld	a,l
	add	a,#IPC_SLOT_DIR
	ld	l,a
	ld	a,(pc_dir)
	ld	d,a
	and	(hl)
	cp	d
	jp	nz,cp_bad		; direction not granted by the ancestor
	dec	l
	ld	d,(hl)
	dec	l
	ld	e,(hl)			; DE = ancestor length
	push	ix
	pop	hl
	ld	a,h
	and	#IPC_BUF_LENGTH_HIGH_MASK
	ld	h,a
	ld	(pc_off),hl		; HL = offset
	add	hl,bc
	jp	c,cp_bad
	ex	de,hl
	or	a
	sbc	hl,de
	jp	c,cp_bad		; offset + length beyond the ancestor
	; Phase 4: address and pages from the ancestor's slot.
	ld	hl,(pc_anc)
	ld	e,(hl)
	inc	l
	ld	d,(hl)			; DE = ancestor address
	ld	hl,(pc_off)
	add	hl,de			; HL = new address
	ld	a,h
	xor	d
	and	#0xE0
	ld	(pc_same),a		; 0: the same first logical page
	ex	de,hl			; DE = new address
	ld	hl,(pc_anc)
	ld	a,(pc_same)
	or	a
	ld	a,l
	jr	z,cf_first
	inc	a
cf_first:
	add	a,#IPC_SLOT_PAGE0
	ld	l,a
	ld	a,(hl)
	ld	(pc_p0),a
	inc	l
	ld	a,(pc_same)
	or	a
	ld	a,(hl)			; same first page: the ancestor's page1
	jr	z,cf_p1
	ld	a,(pc_p0)		; starts in the second page: lies wholly in it
cf_p1:
	ld	(pc_p1),a
cp_store:
	; Phase 5: write the slot.
	ld	hl,(pc_slot)
	ld	(hl),e
	inc	l
	ld	(hl),d
	inc	l
	ld	(hl),c
	inc	l
	ld	(hl),b
	inc	l
	ld	a,(pc_dir)
	ld	(hl),a
	inc	l
	ld	a,(pc_p0)
	ld	(hl),a
	inc	l
	ld	a,(pc_p1)
	ld	(hl),a
	or	a
	ret
cp_bad:
	ld	a,#IPC_EINVAL
	scf
	ret

; ----------------------------------------------------------------------
; Routine: ipc_token
; Purpose:
;   Resolve a request token to its descriptor slot for the running
;   provider.
; Entry:
;   IX = token (bits 13-15 request index; bits 0-12 ignored).
; Exit:
;   Carry clear: HL = slot address.  Carry set: the index is not a live
;   request (not below the depth) or the request belongs to another
;   endpoint than the one running now (ipc_owner[depth - 1]).
; Clobbers:
;   AF, HL.  BC, DE preserved.
; Stack:
;   Two bytes.
; Mapping:
;   None.
; Interrupts:
;   No change; reads cells that only masked code writes (callers are
;   masked, or ipc_copy after its IRQ refusal).
; ----------------------------------------------------------------------
ipc_token::
	push	bc
	push	ix
	pop	hl
	ld	a,h
	rlca
	rlca
	rlca
	and	#7
	ld	c,a			; request index
	ld	a,(ipc_depth)
	or	a
	jr	z,tk_bad
	dec	a
	cp	c
	jr	c,tk_bad		; not a live request
	add	a,#<ipc_owner
	ld	l,a
	ld	h,#>ipc_owner
	ld	b,(hl)			; the endpoint running now
	ld	a,c
	add	a,#<ipc_owner
	ld	l,a
	ld	a,(hl)
	cp	b
	jr	nz,tk_bad		; another endpoint's request
	ld	a,c
	add	a,a
	add	a,a
	add	a,a
	add	a,#<ipc_desc
	ld	l,a
	ld	h,#>ipc_desc
	pop	bc
	or	a
	ret
tk_bad:
	pop	bc
	scf
	ret

; ----------------------------------------------------------------------
; Routine: kos_copy_in / kos_copy_out / ipc_copy
; Purpose:
;   Move bytes between a request's buffer and provider memory (IN: buffer
;   to provider; OUT: provider to buffer), through one borrowed data
;   window per caller page.
; Entry:
;   HL = provider address, DE = offset in the buffer, BC = length,
;   IX = the request token the provider was entered with.  Any IFF.
;   (ipc_copy: A = IPC_DIR_IN or IPC_DIR_OUT.)
; Exit:
;   Carry clear: HL = length moved (0 for length 0).  Carry set: A = EBUSY
;   inside an IRQ, or EINVAL for a bad token, a direction the request does
;   not grant, offset + length beyond the buffer, a provider range that
;   crosses the borrowed window or wraps, or a caller stack (SP - 1) inside
;   the borrowed window.
; Clobbers:
;   AF, BC, DE, HL.
; Stack:
;   Two bytes of the caller's stack.
; Mapping:
;   Window 6 (C000h) shows the caller page, or window 5 (A000h) when the
;   provider range is in C000h and above.  Per chunk: save the window's
;   mirror, map the caller page through sr_map_data6/sr_map_data5, move,
;   map the saved page back: 2 entry writes per caller page touched.
; Interrupts:
;   Unchanged.  An IRQ during the copy restores the interrupted mirrors,
;   so the borrowed window survives, and the IRQ writer keys repair an
;   interrupted pending OUT.
; Implementation walkthrough:
;   1. Refuse inside an IRQ before writing any shared cell.
;   2. Resolve the token and check direction and extent against the slot;
;      derive the caller's logical address.
;   3. Choose the borrowed window so the provider range lies outside it;
;      refuse when the caller's stack lies inside it.
;   4. Per chunk (to the end of the caller's logical page): pick page0 or
;      page1 by the chunk's logical page, borrow the window, move and give
;      the window back.
; ----------------------------------------------------------------------
kos_copy_in::
	ld	a,#IPC_DIR_IN
	jr	ipc_copy
kos_copy_out::
	ld	a,#IPC_DIR_OUT
ipc_copy::
	; Phase 1: IRQ refusal before any cell is written.
	push	af
	ld	a,(_ipc_irq_active)
	or	a
	jp	nz,cy_busy
	pop	af
	ld	(cp_dir),a
	ld	a,b
	or	c
	jr	nz,cy_some
	ld	h,a
	ld	l,a			; nothing to move
	ret
cy_some:
	; Phase 2: token, direction and extent.
	ld	(cp_prov),hl
	ld	(cp_left),bc
	ld	(cp_total),bc
	call	ipc_token
	jp	c,cy_bad
	ld	(cp_slot),hl
	ld	a,l
	add	a,#IPC_SLOT_DIR
	ld	l,a
	ld	a,(cp_dir)
	and	(hl)
	jp	z,cy_bad		; direction not granted
	ld	hl,(cp_slot)
	inc	l
	inc	l
	ld	a,(hl)
	inc	l
	ld	h,(hl)
	ld	l,a			; HL = buffer length
	or	a
	sbc	hl,de
	jp	c,cy_bad
	or	a
	sbc	hl,bc
	jp	c,cy_bad		; offset + length beyond the buffer
	ld	hl,(cp_slot)
	ld	a,(hl)
	inc	l
	ld	h,(hl)
	ld	l,a
	add	hl,de
	ld	(cp_caller),hl		; caller logical address
	; Phase 3: the borrowed window lies outside the provider range.
	ld	hl,(cp_prov)
	add	hl,bc			; provider end, exclusive
	jp	c,cy_bad		; wraps
	ld	a,(cp_prov + 1)
	cp	#0xC0
	ld	a,#5
	jr	nc,cy_window		; provider range at C000h and above
	ld	a,h			; else it must end at or below C000h
	cp	#0xC0
	jr	c,cy_win6
	jp	nz,cy_bad
	ld	a,l
	or	a
	jp	nz,cy_bad
cy_win6:
	ld	a,#6
cy_window:
	ld	(cp_win),a
	; The caller's stack must lie outside the borrowed window: the copy
	; pushes onto it while the window shows the caller page.  SP - 1 is
	; the next byte a push writes.
	ld	hl,#0xFFFF
	add	hl,sp
	rrca
	rrca
	rrca				; A = the window's base address >> 8
	xor	h
	and	#0xE0
	jp	z,cy_bad		; SP - 1 inside the borrowed window
cy_loop:
	; Phase 4: chunk = min(left, room in this caller page).
	ld	hl,(cp_caller)
	ld	a,h
	and	#0x1F
	ld	h,a
	ex	de,hl
	ld	hl,#KOS_DAT_PAGE_SIZE
	or	a
	sbc	hl,de			; room in this caller page
	ld	bc,(cp_left)
	or	a
	sbc	hl,bc
	jr	nc,cy_fits
	add	hl,bc
	ld	b,h
	ld	c,l
cy_fits:
	ld	(cp_chunk),bc
	; page0 while in the buffer's first logical page, else page1
	ld	hl,(cp_slot)
	inc	l
	ld	a,(cp_caller + 1)
	xor	(hl)
	and	#0xE0
	ld	a,l
	jr	z,cy_first
	inc	a
cy_first:
	add	a,#IPC_SLOT_PAGE0 - 1
	ld	l,a
	ld	e,(hl)			; E = caller page
	ld	a,(cp_win)
	cp	#5
	jr	z,cy_map5
	ld	a,(KOS_DAT_SYSTEM + 6)
	ld	(cp_saved),a
	call	sr_map_data6
	ld	hl,#0xC000
	jr	cy_mapped
cy_map5:
	ld	a,(KOS_DAT_SYSTEM + 5)
	ld	(cp_saved),a
	call	sr_map_data5
	ld	hl,#0xA000
cy_mapped:
	ld	de,(cp_caller)
	ld	a,d
	and	#0x1F
	ld	d,a
	add	hl,de			; window address of the caller bytes
	ld	de,(cp_prov)
	ld	bc,(cp_chunk)
	ld	a,(cp_dir)
	cp	#IPC_DIR_IN
	jr	z,ipc_copy_move
	ex	de,hl			; OUT: provider to caller
ipc_copy_move::				; marker: the move with the window borrowed
	ld	a,b
	or	a
	jr	nz,cy_fast
	ld	a,c
	cp	#64
	jr	c,cy_short
cy_fast:
	KOS_FASTCOPY
	jr	cy_moved
cy_short:
	ldir
cy_moved:
	ld	a,(cp_dir)
	cp	#IPC_DIR_IN
	jr	z,cy_prov_in
	ex	de,hl
cy_prov_in:
	ld	(cp_prov),de		; provider address advanced
	ld	a,(cp_saved)
	ld	e,a
	ld	a,(cp_win)
	cp	#5
	jr	z,cy_restore5
	call	sr_map_data6
	jr	cy_restored
cy_restore5:
	call	sr_map_data5
cy_restored:
	ld	hl,(cp_caller)
	ld	bc,(cp_chunk)
	add	hl,bc
	ld	(cp_caller),hl
	ld	hl,(cp_left)
	or	a
	sbc	hl,bc
	ld	(cp_left),hl
	ld	a,h
	or	l
	jp	nz,cy_loop
	ld	hl,(cp_total)
	or	a
	ret
cy_bad:
	ld	a,#IPC_EINVAL
	scf
	ret
cy_busy:
	pop	af
	ld	a,#IPC_EBUSY
	scf
	ret

; ----------------------------------------------------------------------
; Routine: _kos_borrow
; Purpose:
;   Lend a caller page through an undeclared provider DATA window. Bound
;   the run by both the captured descriptor and the page.
; Entry:
;   SDCC call(1): HL token, DE offset, then length (word), direction
;   (byte) and run-length output pointer (word) on the stack. System bank,
;   provider stack and output pointer outside the lent DATA window. Any IFF.
; Exit:
;   DE = borrowed address and *len = run. DE = 0 on refusal, with *len and
;   any existing loan untouched. The callee removes the five stack bytes.
; Clobbers:
;   AF, BC, HL. IX, IY and alternate registers preserved.
; Stack:
;   Saves IX, IY and up to four words, plus called routines' return words.
; Mapping / Interrupts:
;   DATA6 if undeclared, else undeclared DATA5. Registered comparing writers
;   change DAT with IFF unchanged. IRQ context refuses. The IRQ trampoline
;   restores the interrupted map or completes its pending writer.
; Implementation walkthrough:
;   1. Check context, owner, token, direction and extent.
;   2. Choose the undeclared window and resolve the page and run within it.
;      Only after validation release this request's previous loan.
;   3. Write the run, save the displaced page and owner, map the page and
;      return its window address.
; ----------------------------------------------------------------------
BORROW_LENGTH = 6
BORROW_DIR    = 8
BORROW_RUN    = 9
_kos_borrow::
	push	ix
	push	iy
	ld	iy,#0
	add	iy,sp
	push	hl
	pop	ix			; token for ipc_token

	; Phase 1: context, owner, direction and extent.
	ld	hl,#_ipc_bulk_owner
	ld	a,(_ipc_irq_active)
	or	(hl)
	jp	nz,br_bad
	ld	a,(_ipc_borrow_window)
	or	a
	jr	z,br_token
	ld	a,(_ipc_borrow_index)
	inc	a
	ld	hl,#ipc_depth
	cp	(hl)
	jp	c,br_bad		; an outer request holds the window
br_token:
	call	ipc_token
	jp	c,br_bad
	push	hl
	pop	ix			; validated descriptor
	ld	a,BORROW_DIR(iy)
	or	a
	jp	z,br_bad
	ld	c,a
	and	IPC_SLOT_DIR(ix)
	cp	c
	jp	nz,br_bad
	ld	c,BORROW_LENGTH(iy)
	ld	b,BORROW_LENGTH + 1(iy)
	ld	a,b
	or	c
	jp	z,br_bad
	ld	l,IPC_SLOT_LENGTH(ix)
	ld	h,IPC_SLOT_LENGTH + 1(ix)
	sbc	hl,de			; extent - offset, carry clear from OR
	jp	c,br_bad
	jp	z,br_bad
	sbc	hl,bc
	jr	nc,br_extent_fit
	add	hl,bc
	ld	b,h
	ld	c,l
br_extent_fit:
	; Phase 2: choose the provider's undeclared DATA window.
	ld	a,(ipc_depth)
	dec	a
	add	a,#<ipc_owner
	ld	l,a
	ld	h,#>ipc_owner
	ld	a,(hl)
	add	a,a
	add	a,a
	add	a,a
	add	a,#<ipc_ep + IPC_EP_DATA6
	ld	l,a
	ld	h,#>ipc_ep
	ld	a,(hl)
	or	a
	ld	a,#6
	jr	z,br_window
	dec	l			; IPC_EP_DATA5
	ld	a,(hl)
	or	a
	jp	nz,br_bad
	ld	a,#5
br_window:
	push	af			; selected window

	ld	l,IPC_SLOT_ADDR(ix)
	ld	h,IPC_SLOT_ADDR + 1(ix)
	add	hl,de
	ld	a,h
	xor	IPC_SLOT_ADDR + 1(ix)
	and	#0xE0
	ld	d,IPC_SLOT_PAGE0(ix)
	jr	z,br_page
	ld	d,IPC_SLOT_PAGE1(ix)
br_page:
	ld	a,h
	and	#0x1F
	ld	h,a
	ld	a,d			; caller physical page
	ex	de,hl			; DE = in-page offset
	ld	hl,#KOS_DAT_PAGE_SIZE
	or	a
	sbc	hl,de			; room in the caller page
	sbc	hl,bc
	jr	nc,br_page_fit
	add	hl,bc
	ld	b,h
	ld	c,l
br_page_fit:
	push	af			; caller page
	ld	a,(_ipc_borrow_window)
	or	a
	jr	z,br_restored
	push	bc
	push	de
	call	_kos_borrow_release
	pop	de
	pop	bc
br_restored:
	pop	af
	pop	hl			; H = selected window
	ld	l,a			; L = caller physical page
	push	hl

	; Phase 3: output the run length and save the exact displaced page.
	ld	l,BORROW_RUN(iy)
	ld	h,BORROW_RUN + 1(iy)
	ld	(hl),c
	inc	hl
	ld	(hl),b
	pop	bc			; B = window, C = caller page
	ld	a,(ipc_depth)
	dec	a
	ld	(_ipc_borrow_index),a
	ld	a,b
	add	a,#<KOS_DAT_SYSTEM
	ld	l,a
	ld	h,#>KOS_DAT_SYSTEM
	ld	a,(hl)
	ld	(borrow_saved),a
	ld	a,b
	ld	(_ipc_borrow_window),a
	rrca
	rrca
	rrca
	or	d
	ld	d,a			; DE = window address of the run
	push	de
	ld	e,c
	ld	a,b
	cp	#6
	jr	z,br_map6
	call	sr_map_data5
	jr	br_mapped
br_map6:
	call	sr_map_data6
br_mapped:
	pop	de
	jr	br_return
br_bad:
	ld	de,#0
br_return:
	pop	iy
	pop	ix
	pop	hl			; return address
	pop	bc
	pop	bc
	inc	sp			; remove length, direction, output pointer
	jp	(hl)

; ----------------------------------------------------------------------
; Routine: _kos_borrow_release
; Purpose:
;   Restore the displaced DATA page and end the current request's loan.
; Entry:
;   System bank, provider stack outside the borrowed window, any IFF.
; Exit:
;   Restores and clears an owned loan. Leaves an outer loan live. No result.
; Clobbers:
;   AF, BC, HL, E.
; Stack / Mapping / Interrupts:
;   Writer return word only. The registered writers restore the mirror
;   and DAT entry with IFF unchanged.
; Implementation walkthrough:
;   1. Confirm ownership of the live loan.
;   2. Restore the saved page and then clear the loan record.
; ----------------------------------------------------------------------
_kos_borrow_release::
	ld	a,(_ipc_borrow_window)
	or	a
	ret	z
	ld	b,a
	ld	a,(_ipc_borrow_index)
	inc	a
	ld	hl,#ipc_depth
	cp	(hl)
	ret	nz
	ld	hl,#borrow_saved
	ld	e,(hl)
	ld	a,b
	cp	#6
	jr	z,br_restore6
	call	sr_map_data5
	jr	br_released
br_restore6:
	call	sr_map_data6
br_released:
	xor	a
	ld	(_ipc_borrow_window),a
	ret

ipc_call_end::

; ---- fixed: C adapters and table setup ------------------------------------------

; C view of a call: struct kos_ipc_msg (kernel/ipc/ipc_core.h), whose
; IPC_MSG_* offsets come from kernel/ipc/ipc_layout.h through kos_abi.inc.

; ----------------------------------------------------------------------
; Routine: _kos_ipc_call
; Purpose:
;   SDCC adapter for kos_ipc_peer: int16_t kos_ipc_call(uint8_t endpoint,
;   struct kos_ipc_msg *msg).
; Entry:
;   A = endpoint index, DE = message (sdcccall(1)).  System bank; the
;   rules of kos_ipc_peer apply (not inside an IRQ handler; a depth-0
;   caller's SP is not on the driver stack).
; Exit:
;   DE = the provider's HL result, with its DE and BC stored in the
;   message's reply words; or DE = -errno for a structural refusal (the
;   reply words are then unchanged).
; Clobbers:
;   AF, BC, HL.  IX and IY preserved.
; Stack:
;   Eight bytes plus kos_ipc_peer's use.
; Mapping / Interrupts:
;   As kos_ipc_peer: the caller's windows 3-6 and IFF are restored.
; ----------------------------------------------------------------------
_kos_ipc_call::
	push	ix
	push	iy
	push	de
	call	ic_load
	call	kos_ipc_peer
	jr	ic_done

; ----------------------------------------------------------------------
; Routine: _kos_ipc_call_pages
; Purpose:
;   SDCC adapter for kos_ipc_nucleus: int16_t kos_ipc_call_pages(uint8_t
;   endpoint, struct kos_ipc_msg *msg), where the message's buffer field
;   points at a prepared slot image naming physical pages.
; Entry:
;   As _kos_ipc_call; nucleus code at depth 0 only.
; Exit / Clobbers / Stack / Mapping / Interrupts:
;   As _kos_ipc_call; refusals are kos_ipc_nucleus's.
; ----------------------------------------------------------------------
_kos_ipc_call_pages::
	push	ix
	push	iy
	push	de
	call	ic_load
	call	kos_ipc_nucleus
ic_done:
	pop	ix			; the message
	jr	c,ic_refused
	ld	IPC_MSG_REPLY_DE(ix),e
	ld	IPC_MSG_REPLY_DE + 1(ix),d
	ld	IPC_MSG_REPLY_BC(ix),c
	ld	IPC_MSG_REPLY_BC + 1(ix),b
	ex	de,hl
	jr	ic_out
ic_refused:
	neg				; A = errno (1-127), never 0
	ld	e,a
	ld	d,#0xFF
ic_out:
	pop	iy
	pop	ix
	ret

; ic_load: DE = message; loads B, C, DE, HL, IX, IY from it.  A kept.
ic_load:
	push	de
	pop	ix
	ld	b,IPC_MSG_OP(ix)
	ld	c,IPC_MSG_OBJECT(ix)
	ld	e,IPC_MSG_DE(ix)
	ld	d,IPC_MSG_DE + 1(ix)
	ld	l,IPC_MSG_HL(ix)
	ld	h,IPC_MSG_HL + 1(ix)
	push	hl
	ld	l,IPC_MSG_WORD(ix)
	ld	h,IPC_MSG_WORD + 1(ix)
	push	hl
	ld	l,IPC_MSG_BUFFER(ix)
	ld	h,IPC_MSG_BUFFER + 1(ix)
	push	hl
	pop	ix
	pop	iy
	pop	hl
	ret

; ----------------------------------------------------------------------
; Routine: _kos_map_code
; Purpose:
;   SDCC adapter for the CODE-pair writer: void kos_map_code(uint16_t
;   pages), mapping system windows 3-4 to pages (low byte window 3, high
;   byte window 4) - how a caller puts back a CODE pair it saved from the
;   system mirror before a call that may leave another pair mapped.
; Entry:
;   HL = pages (sdcccall(1)).  System bank, fixed caller, stable SP.
; Exit:
;   Windows 3-4 and their mirror entries name the pages.
; Clobbers:
;   AF, BC, DE, HL.
; Stack:
;   None beyond the writer's return.
; Mapping / Interrupts:
;   Only through sr_map_code; IFF unchanged.
; ----------------------------------------------------------------------
_kos_map_code::
	ex	de,hl
	jp	sr_map_code

; ----------------------------------------------------------------------
; Routine: _kos_copy_in / _kos_copy_out
; Purpose:
;   Driver SDCC wrappers for ipc_copy (drivers/include/driver.h):
;   int16_t kos_copy_in(uint16_t token, uint16_t offset, void *dst,
;   uint16_t length) and kos_copy_out(token, offset, const void *src,
;   length).
; Entry:
;   HL = token, DE = offset, then the provider address and length on the
;   stack (sdcccall(1); the callee removes them).  A provider running for
;   that request.
; Exit:
;   DE = bytes copied, or -errno (ipc_copy's refusals: EBUSY in an IRQ
;   handler, EINVAL for the token, direction, extent or provider range).
; Clobbers:
;   AF, BC, HL.  IX and IY preserved (IX carries the token only inside).
; Stack:
;   Removes its four argument bytes; two bytes for IX meanwhile.
; Mapping / Interrupts:
;   As ipc_copy: one borrowed data window per chunk, restored; IFF
;   unchanged.
; ----------------------------------------------------------------------
_kos_copy_in::
	ld	a,#IPC_DIR_IN
	jr	kt_copy
_kos_copy_out::
	ld	a,#IPC_DIR_OUT
kt_copy:
	push	ix			; IX, return, address, length
	push	hl
	pop	ix			; IX = token
	ld	hl,#4
	add	hl,sp
	ld	c,(hl)
	inc	hl
	ld	b,(hl)			; BC = provider address
	inc	hl
	push	bc
	ld	c,(hl)
	inc	hl
	ld	b,(hl)			; BC = length
	pop	hl			; HL = provider address; A = direction
	call	ipc_copy
	pop	ix
	jr	c,kt_refused
	ex	de,hl
	jr	kt_drop
kt_refused:
	neg
	ld	e,a
	ld	d,#0xFF
kt_drop:
	pop	hl			; return address
	pop	bc			; address, length: the callee's
	pop	bc
	jp	(hl)

; ----------------------------------------------------------------------
; Routine: _ipc_request_slot
; Purpose:
;   C view of ipc_token: const struct ipc_slot_image *ipc_request_slot(
;   uint16_t token), the descriptor slot of the running provider's own live
;   request, for the token-taking services written in C.
; Entry:
;   HL = token (sdcccall(1)).
; Exit:
;   DE = slot address, or 0 when the token does not name a live request of
;   the endpoint running now.
; Clobbers:
;   AF, HL.  BC, IX and IY preserved.
; Stack:
;   Four bytes.
; Mapping / Interrupts:
;   None; no change (reads cells only masked code writes).
; ----------------------------------------------------------------------
_ipc_request_slot::
	push	ix
	push	hl
	pop	ix
	call	ipc_token
	pop	ix
	ex	de,hl
	ret	nc
	ld	de,#0
	ret

; ----------------------------------------------------------------------
; Routine: _kos_map_data5 / _kos_map_data6
; Purpose:
;   SDCC adapters for the DATA writers: void kos_map_data5(uint8_t page)
;   and kos_map_data6(uint8_t page) map system window 5 (A000h) or 6
;   (C000h) to page through the comparing writer (mirror first, OUT only
;   when it differs).
; Entry:
;   A = page (sdcccall(1)).  System bank, fixed caller.
; Exit:
;   The window and its mirror entry name the page.
; Clobbers:
;   AF, BC, DE, HL.
; Stack:
;   None beyond the writer's return.
; Mapping / Interrupts:
;   Only through sr_map_data5 / sr_map_data6; IFF unchanged.
; ----------------------------------------------------------------------
_kos_map_data5::
	ld	e,a
	jp	sr_map_data5
_kos_map_data6::
	ld	e,a
	jp	sr_map_data6

; ----------------------------------------------------------------------
; Routine: kos_c_enter / kos_c_leave
; Purpose:
;   The fixed halves of a C handler's shim.  The link generates one shim
;   per C endpoint in the driver's CODE pair (tools/kernelplace.py
;   shim_source):
;       CALL kos_c_enter / CALL body / JP kos_c_leave
;   kos_c_enter turns the handler registers into a struct kos_request
;   (drivers/include/driver.h) on the driver stack; kos_c_leave returns
;   the body's result with the reply words and restores IY.
; Entry:
;   kos_c_enter: the handler registers (A caller, B op, C object, DE, HL,
;   IX token, IY buffer word); stack: the shim's return, the dispatcher's
;   return.  kos_c_leave: DE = the body's int16_t result, the request
;   below the shim's continuation as kos_c_enter left it.
; Exit:
;   kos_c_enter returns to the shim with HL = the request.  kos_c_leave
;   returns to the dispatcher with HL = result, DE = reply_de, BC =
;   reply_bc, IY = the buffer word it was entered with.
; Clobbers:
;   kos_c_enter: HL, IY.  kos_c_leave: AF, BC, DE, HL, IY (restored).
; Stack:
;   The 16-byte request: HL in the slot the shim's return address held,
;   then DE, IY, the zeroed reply words, IX, BC and AF below it, plus the
;   body's use.  No EX (SP),IY: the shim's return travels in HL.
; Mapping / Interrupts:
;   None; unchanged.  Every word stays above SP while it is live.
; Implementation walkthrough:
;   1. Swap the shim's return address with HL: the argument takes the
;      request's top word (hl), the return address is held in HL.
;   2. Push de, word (IY), reply_bc = 0, reply_de = 0, token, BC, AF.
;   3. Push the return and return to the shim with HL = SP + 2.
;   4. Leave: drop AF, BC and the token, pop the reply words and IY, step
;      over de and hl, return.
; ----------------------------------------------------------------------
kos_c_enter::
	; Phase 1: hl = the caller's HL; HL = the shim's continuation.
	ex	(sp),hl
	; Phase 2: the rest of the request, top down.
	push	de			; de
	push	iy			; word
	ld	iy,#0
	push	iy			; reply_bc = 0
	push	iy			; reply_de = 0
	push	ix			; token
	push	bc			; object, op
	push	af			; pad, caller
	; Phase 3: back to the shim with HL = the request.
	push	hl
	ld	hl,#2
	add	hl,sp
	ret
kos_c_leave::
	; Phase 4: HL = result, DE/BC = reply words, IY = word.
	ex	de,hl
	pop	af
	pop	bc
	pop	de			; AF, BC and token dropped
	pop	de			; reply_de
	pop	bc			; reply_bc
	pop	iy			; the caller's IY
	inc	sp
	inc	sp
	inc	sp
	inc	sp			; de and hl dropped
	ret

; ----------------------------------------------------------------------
; Routine: _ipc_core_init
; Purpose:
;   Empty endpoint and channel tables before any endpoint is installed:
;   no endpoint, every channel free with tag = row (generation 0), no
;   request and no prepared image.
; Entry:
;   Boot, system bank, before the first bind or call.
; Exit:
;   Tables set.
; Clobbers:
;   AF, BC, HL.
; Stack / Mapping / Interrupts:
;   No use; no DAT write; no change.
; ----------------------------------------------------------------------
_ipc_core_init::
	ld	hl,#ipc_ep
	ld	b,#IPC_EP_ROWS * IPC_EP_SIZE
	xor	a
100$:
	ld	(hl),a
	inc	hl
	djnz	100$
	ld	hl,#ipc_chan
	ld	bc,#IPC_CH_ROWS << 8	; B = rows left, C = row
101$:
	ld	(hl),c			; tag = row: generation 0
	inc	hl
	ld	(hl),#IPC_CH_FREE
	inc	hl
	ld	(hl),a
	inc	hl
	ld	(hl),a
	inc	hl
	inc	c
	djnz	101$
	ld	(ipc_depth),a
	ld	h,a
	ld	l,a
	ld	(ipc_prepared),hl
	ret

; ---- fixed data: tables ---------------------------------------------------------
; Each table must lie inside one 256-byte page (8-bit offset arithmetic).
; Placement rule: _IPC_TABLES holds only these tables and starts on a
; 256-byte boundary.  The assembler cannot see the linked base (sdldz80
; ignores .bndry), so the checks after the tables prove the layout from an
; aligned base; the self-test checks the linked addresses.

; Channel row rules, kept by bind and release, relied on by ipc_user_call:
; the tag is generation (1-7) << 5 | row, so tag 00h is never issued and
; handle 00h never matches; release sets owner FFh and keeps the tag; bind
; takes the next generation, and its allocation cursor advances past the
; row it binds, so a just-released row is the last to be reused.
	.area _IPC_TABLES
_ipc_ep::				; the C name (kernel/ipc/ipc_core.h)
ipc_ep::	.ds	IPC_EP_ROWS * IPC_EP_SIZE	; endpoint rows
_ipc_chan::
ipc_chan::	.ds	IPC_CH_ROWS * IPC_CH_SIZE	; channel rows
ipc_desc::	.ds	IPC_MAX_DEPTH * IPC_SLOT_SIZE	; one slot per request
_ipc_owner::				; the C name (kernel/ipc/ipc_core.h)
ipc_owner::	.ds	IPC_MAX_DEPTH			; endpoint of each live request
ipc_tables_end::

	.macro	IPC_ONE_PAGE first, end
	.ifne	((first - ipc_ep) / 256) - ((end - 1 - ipc_ep) / 256)
	.error	1	; a table crosses a 256-byte page
	.endif
	.endm
	IPC_ONE_PAGE	ipc_ep, ipc_chan
	IPC_ONE_PAGE	ipc_chan, ipc_desc
	IPC_ONE_PAGE	ipc_desc, ipc_owner
	IPC_ONE_PAGE	ipc_owner, ipc_tables_end

; ---- fixed data: dispatcher state ------------------------------------------------

	.area _DATA
_ipc_depth::			; the C name (kernel/ipc/ipc_core.h)
ipc_depth::	.ds	1	; live requests (0 = none)
ipc_prepared::	.ds	2	; kos_ipc_nucleus slot image for the next peer call
ipc_target:	.ds	1	; endpoint being admitted
ipc_entry:	.ds	2	; admitted handler
ipc_peer_sp:	.ds	2	; a depth-0 peer caller's SP
pe_token:	.ds	2
pe_caller:	.ds	1
pe_hl:		.ds	2
pe_de:		.ds	2
pe_bc:		.ds	2
pe_err:		.ds	1
pc_slot:	.ds	2
pc_anc:		.ds	2
pc_off:		.ds	2
pc_dir:		.ds	1
pc_p0:		.ds	1
pc_p1:		.ds	1
pc_same:	.ds	1
cp_dir:		.ds	1
cp_win:		.ds	1
cp_saved:	.ds	1
cp_prov:	.ds	2
cp_left:	.ds	2
cp_total:	.ds	2
cp_chunk:	.ds	2
cp_caller:	.ds	2
cp_slot:	.ds	2
; The single DATA-window loan. A retiring owner clears the window; on
; peer return the activation frame restores the caller's exact windows.
_ipc_borrow_window::	.ds	1	; 0 = no loan, otherwise 5 or 6
_ipc_borrow_index::	.ds	1	; owning request index
borrow_saved:		.ds	1	; displaced system DATA page
