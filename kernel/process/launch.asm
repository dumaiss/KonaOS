; KonaOS Mk2 common process launch/resume gates.
; The system-context launcher keeps SP, IX, mapping value, IFF and the
; single-depth syscall gate's DAT state per exec depth. User parents keep
; their gate frames in common memory; depth zero uses the boot stack.
; Launch requests contain +0 page-zero identity, +1..2 entry, +3 depth,
; +4..5 stack_top. The child enters its DAT image with the raw-return trap
; below its entry. Resume restores the exact parent image and continuation.
; Before restoring a gate frame, SP moves below it so NMI pushes cannot
; write into its live bytes. DAT restore calls use this free stack space.
; Common state stays reachable across system/working selection.

	.module process_launch
	.include "hardware.inc"
	.include "memory.inc"
	.include "map_ops.inc"

	.globl _kos_process_launch
	.globl _kos_process_resume
	.globl _kos_process_continuation_size
	.globl kos_proc_gate_sp
	.globl kos_proc_gate_latch
	.globl kos_proc_gate_iff
	.globl kos_process_return_trap
	.globl _kos_process_page_zero_vector
	.globl kos_proc_cont
	.globl kos_proc_ix
	.globl kos_proc_latch
	.globl kos_proc_iff
	.globl kos_proc_frames
	.globl kos_proc_frames_end
	.globl kos_gate_saved_sp
	.globl kos_gate_saved_latch
	.globl kos_gate_saved_iff
	.globl kos_proc_index
	.globl kos_proc_status
	.globl kos_proc_bank
	.globl kos_proc_entry
	.globl kos_syscall_entry
	.globl kos_gate_stack_top
	.globl __kos_mode_fault
	.globl _process_abort

	.area _COMMON

; ---------------------------------------------------------------------------
; _kos_process_launch - enter one child process (C name kos_process_launch).
;
; Entry: system context (kernel context), HL = launch request.
; ---------------------------------------------------------------------------
_kos_process_launch::
	; Read the request before any state change.  Bank 7 is not a
	; process bank.
	ld	a,(hl)
	KOS_MAP_PROGRAM_CHECK __kos_mode_fault
	ld	(kos_proc_bank),a
	inc	hl
	ld	e,(hl)
	inc	hl
	ld	d,(hl)
	ld	(kos_proc_entry),de
	inc	hl
	ld	a,(hl)
	ld	(kos_proc_index),a
	inc	hl
	ld	e,(hl)
	inc	hl
	ld	d,(hl)
	ld	(kos_proc_stack_top),de

	; Snapshot IFF2 before DI clears it, then mask IRQs.
	; IFF2 is read up to three times: on the board an interrupt
	; accepted right after LD A,I makes that read report 0 (the
	; documented LD A,I behaviour), and the interrupt's own EI/RETI
	; makes the next read true.
	ld	a,i
	jp	pe,launch_iff1
	ld	a,i
	jp	pe,launch_iff1
	ld	a,i
launch_iff1:
	di
	ld	a,#0
	jp	po,001$
	inc	a
001$:
	ld	(kos_proc_iff_tmp),a

	; Capture the launch call site's SP before any push.  This is the
	; continuation resume point (it points at the return address into
	; the C launch wrapper).
	ld	hl,#0
	add	hl,sp
	ld	(kos_proc_sp_tmp),hl

	; Save the launcher latch; reject a caller that is not in system context.
	KOS_MAP_CURRENT
	ld	(kos_proc_latch_tmp),a
	KOS_MAP_IS_SYSTEM
	jp	nz,__kos_mode_fault

	; saved_latch[index] = latch
	ld	hl,#kos_proc_latch
	ld	a,(kos_proc_index)
	ld	e,a
	ld	d,#0
	add	hl,de
	ld	a,(kos_proc_latch_tmp)
	ld	(hl),a

	; saved_iff[index] = iff
	ld	hl,#kos_proc_iff
	ld	a,(kos_proc_index)
	ld	e,a
	ld	d,#0
	add	hl,de
	ld	a,(kos_proc_iff_tmp)
	ld	(hl),a

	; Shadow the single-depth syscall-gate transition state.  The
	; child's syscalls overwrite kos_gate_saved_*, so a user launcher
	; keeps its own copy at the depth of its continuation.  Depth 0 is
	; the kernel launcher: it has no gate state and no child of its own
	; to shadow against.
	ld	a,(kos_proc_index)
	or	a
	jr	z,002$

	; gate_latch[index] = kos_gate_saved_latch
	ld	hl,#kos_proc_gate_latch
	ld	a,(kos_proc_index)
	ld	e,a
	ld	d,#0
	add	hl,de
	ld	a,(kos_gate_saved_latch)
	ld	(hl),a

	; gate_iff[index] = kos_gate_saved_iff
	ld	hl,#kos_proc_gate_iff
	ld	a,(kos_proc_index)
	ld	e,a
	ld	d,#0
	add	hl,de
	ld	a,(kos_gate_saved_iff)
	ld	(hl),a

	; gate_sp[index] = kos_gate_saved_sp
	ld	hl,(kos_gate_saved_sp)
	ld	(kos_proc_gate_tmp),hl
	ld	hl,#kos_proc_gate_sp
	ld	a,(kos_proc_index)
	add	a,a			; 2 * index
	ld	e,a
	ld	d,#0
	add	hl,de
	ld	a,(kos_proc_gate_tmp)
	ld	(hl),a
	inc	hl
	ld	a,(kos_proc_gate_tmp+1)
	ld	(hl),a
002$:
	; The board's own gate state, if any (Mk2: the crossing's DAT block),
	; kept for this depth; the child starts with no open crossing.
	KOS_MAP_GATE_SUSPEND

	; saved_sp[index] = captured SP
	ld	hl,#kos_proc_cont
	ld	a,(kos_proc_index)
	add	a,a			; 2 * index
	ld	e,a
	ld	d,#0
	add	hl,de
	ld	a,(kos_proc_sp_tmp)
	ld	(hl),a
	inc	hl
	ld	a,(kos_proc_sp_tmp+1)
	ld	(hl),a

	; saved_ix[index] = IX.  IX is the C launcher's frame pointer and is
	; callee-saved; the child clobbers it, so the resume must restore it
	; before RET or the C epilogue's SP=IX would use a stale value.
	ld	hl,#kos_proc_ix
	ld	a,(kos_proc_index)
	add	a,a
	ld	e,a
	ld	d,#0
	add	hl,de
	push	ix
	pop	de
	ld	(hl),e
	inc	hl
	ld	(hl),d

	; Depth 0 (the kernel launcher) needs no frame copy: its stack is the
	; boot stack, which the child never touches.  A user parent's gate
	; frame is copied to kos_proc_frames[index-1].
	ld	a,(kos_proc_index)
	or	a
	jr	z,003$
	dec	a			; frame area 0..KOS_EXEC_MAX_DEPTH - 2
	; HL = a * KOS_EXEC_FRAME_SAVE.  The factor is a shift chain
	; (a + 2a = 3a, then four doublings = 48a) because the Z80 has no
	; multiply; KOS_EXEC_FRAME_SAVE in kernel/include/process.h is
	; pinned against this chain by kernel/include/process.h.
	ld	l,a
	ld	h,#0
	ld	d,h
	ld	e,l			; DE = a
	add	hl,hl			; 2a
	add	hl,de			; 3a
	add	hl,hl			; 6a
	add	hl,hl			; 12a
	add	hl,hl			; 24a
	add	hl,hl			; 48a = a * KOS_EXEC_FRAME_SAVE
	ld	de,#kos_proc_frames
	add	hl,de			; HL = frame destination
	push	hl			; save destination
	ld	hl,#kos_proc_cont
	ld	a,(kos_proc_index)
	add	a,a
	ld	e,a
	ld	d,#0
	add	hl,de
	ld	e,(hl)
	inc	hl
	ld	d,(hl)			; DE = saved SP
	push	de			; save source
	ld	hl,#kos_gate_stack_top
	or	a
	sbc	hl,de			; HL = gate stack bytes in use
	ld	b,h
	ld	c,l			; BC = length
	pop	hl			; HL = source
	pop	de			; DE = destination
	ldir
003$:
	; Enter working context over the child bank; everything after this OUT is
	; fetched from common memory.
	ld	a,(kos_proc_bank)
	KOS_MAP_APP

	; Build the child stack: SP = the request's
	; stack_top, the trap below it, the entry on top.  The first push
	; lands at top-2..top-1 inside the child's pages, so the reserved
	; stack is [top-stack_size, top) and the entry sees SP = top - 2.
	ld	sp,(kos_proc_stack_top)
	ld	hl,#kos_process_return_trap
	push	hl
	ld	hl,(kos_proc_entry)
	push	hl

	; The startup block (v1) lives at 0080h in the child page zero;
	; the program is entered with HL = 0080h.  A program that ignores
	; HL is unaffected.  The RET enters the child with interrupts
	; enabled; the trap address stays on the stack.
	ld	hl,#0x0080
	ei
	ret

; ---------------------------------------------------------------------------
; kos_process_return_trap - a process entry returned instead of exiting.
;
; Entered via RET on the child stack in working context.  A raw entry return is
; a process fault: exit through the kernel teardown path with
; KOS_EFAULT.  The switch to the common gate stack happens before the
; mapping change, and the nucleus continuation is called only in system context.
; ---------------------------------------------------------------------------
kos_process_return_trap::
	di
	ld	a,(kos_proc_bank)
	ld	sp,#kos_gate_stack_top
	KOS_MAP_SYSTEM
	call	_process_abort
	jp	__kos_mode_fault	; process_abort does not return

; ---------------------------------------------------------------------------
; _kos_process_resume - restore the suspended launcher exactly (C name
; kos_process_resume).
;
; Entry: system context (nucleus teardown), interrupts disabled, HL = resume
; request.  Never returns to its caller.
; ---------------------------------------------------------------------------
_kos_process_resume::
	di
	ld	e,(hl)
	inc	hl
	ld	d,(hl)
	inc	hl
	ld	a,(hl)
	ld	(kos_proc_index),a
	ld	(kos_proc_status),de

	; IX = saved_sp[index]
	ld	hl,#kos_proc_cont
	ld	a,(kos_proc_index)
	add	a,a
	ld	e,a
	ld	d,#0
	add	hl,de
	ld	a,(hl)
	inc	hl
	ld	h,(hl)
	ld	l,a
	push	hl
	pop	ix

	; Restore the gate frame for a user parent (index >= 1).  The LDIR
	; begins the stackless window: nothing below touches the stack until
	; SP is restored.  SP moves to the frame's base first: an NMI (the
	; real-time interrupt, 4.12) is not masked and pushes wherever SP
	; points, so it must point below the bytes being restored - into the
	; gate stack's free part - never inside them.
	ld	a,(kos_proc_index)
	or	a
	jr	z,004$
	dec	a			; frame area 0..KOS_EXEC_MAX_DEPTH - 2
	; HL = a * KOS_EXEC_FRAME_SAVE.  The factor is a shift chain
	; (a + 2a = 3a, then four doublings = 48a) because the Z80 has no
	; multiply; KOS_EXEC_FRAME_SAVE in kernel/include/process.h is
	; pinned against this chain by kernel/include/process.h.
	ld	l,a
	ld	h,#0
	ld	d,h
	ld	e,l			; DE = a
	add	hl,hl			; 2a
	add	hl,de			; 3a
	add	hl,hl			; 6a
	add	hl,hl			; 12a
	add	hl,hl			; 24a
	add	hl,hl			; 48a = a * KOS_EXEC_FRAME_SAVE
	ld	de,#kos_proc_frames
	add	hl,de			; HL = frame source
	push	hl			; save source
	push	ix
	pop	bc			; BC = saved SP
	ld	hl,#kos_gate_stack_top
	or	a
	sbc	hl,bc			; HL = bytes to restore
	ld	b,h
	ld	c,l			; BC = length
	pop	hl			; HL = source
	push	ix
	pop	de			; DE = destination (saved SP)
	ld	sp,ix			; below the frame (see above)
	ldir

004$:
	; Restore the launcher latch (no stack access).
	ld	hl,#kos_proc_latch
	ld	a,(kos_proc_index)
	ld	e,a
	ld	d,#0
	add	hl,de
	ld	a,(hl)
	KOS_MAP_RESTORE

	; Put the resumed process's own syscall-gate transition state back;
	; the child's last syscalls left theirs in the common single-depth
	; copy.  Still inside the stackless window (plain loads and stores).
	ld	a,(kos_proc_index)
	or	a
	jr	z,006$

	; kos_gate_saved_latch = gate_latch[index]
	ld	hl,#kos_proc_gate_latch
	ld	a,(kos_proc_index)
	ld	e,a
	ld	d,#0
	add	hl,de
	ld	a,(hl)
	ld	(kos_gate_saved_latch),a

	; kos_gate_saved_iff = gate_iff[index]
	ld	hl,#kos_proc_gate_iff
	ld	a,(kos_proc_index)
	ld	e,a
	ld	d,#0
	add	hl,de
	ld	a,(hl)
	ld	(kos_gate_saved_iff),a

	; kos_gate_saved_sp = gate_sp[index]
	ld	hl,#kos_proc_gate_sp
	ld	a,(kos_proc_index)
	add	a,a			; 2 * index
	ld	e,a
	ld	d,#0
	add	hl,de
	ld	e,(hl)
	inc	hl
	ld	d,(hl)
	ld	(kos_gate_saved_sp),de
006$:
	; The board's own gate state for this depth back (Mk2: the parent's
	; crossing open again; at depth 0 the child's last one closed).
	KOS_MAP_GATE_RESUME

	; Restore the launcher SP; the next RET returns to the launch call
	; site.  From here to RET there is no stack access.
	ld	sp,ix

	; Restore IX to the C launcher's frame pointer so its epilogue is
	; valid.  LD IX,(nn) needs the value in common memory first.
	ld	hl,#kos_proc_ix
	ld	a,(kos_proc_index)
	add	a,a
	ld	e,a
	ld	d,#0
	add	hl,de
	ld	e,(hl)
	inc	hl
	ld	d,(hl)
	ld	(kos_proc_ix_tmp),de
	ld	ix,(kos_proc_ix_tmp)

	ld	hl,(kos_proc_status)
	or	a			; carry clear: SYS_EXEC success

	; Restore the launcher IFF exactly.  User parents were suspended by
	; the syscall gate with interrupts masked, so this is only set for
	; the kernel launcher.
	ld	a,(kos_proc_index)
	ld	e,a
	ld	d,#0
	ld	hl,#kos_proc_iff
	add	hl,de
	ld	a,(hl)
	or	a
	jr	z,005$
	ei
005$:
	ld	hl,(kos_proc_status)
	or	a
	ret

; ---------------------------------------------------------------------------
; _kos_process_continuation_size - gate-stack bytes in use by the caller.
;
; C name kos_process_continuation_size.  Returns HL = kos_gate_stack_top
; minus the caller's SP (the caller's frame on the gate stack).  Called
; from the same SYS_EXEC frame for the preflight and immediately before
; the launch, so the two measurements must match.
; ---------------------------------------------------------------------------
_kos_process_continuation_size::
	ld	hl,#0
	add	hl,sp
	inc	hl
	inc	hl			; caller SP (undo the call's push)
	ex	de,hl			; DE = caller SP
	ld	hl,#kos_gate_stack_top
	or	a
	sbc	hl,de			; HL = gate_top - caller SP
	ex	de,hl			; SDCC 16-bit return is in DE
	ret

	.area _COMMON_DATA

; The three bytes every process page zero carries at 0030h.  Emitted as
; data so the loader can copy one deterministic vector into any bank
; (C name kos_process_page_zero_vector).
_kos_process_page_zero_vector::
	.db	0xC3			; JP kos_syscall_entry
	.dw	kos_syscall_entry

; Continuation state (common RAM, kernel-lifetime).  The C side selects a
; depth and reads/writes only through these arrays.  All of it is read by
; the resume gate inside the stackless window, between the frame LDIR and
; the latch restore, while the mapping is still the child's.
kos_proc_cont::
	.ds	8			; saved SP per depth (2 * KOS_EXEC_MAX_DEPTH)
kos_proc_ix::
	.ds	8			; saved IX (C frame pointer) per depth
kos_proc_latch::
	.ds	4			; saved latch per depth
kos_proc_iff::
	.ds	4			; saved IFF2 per depth
kos_proc_index::
	.ds	1			; active depth for the primitive
kos_proc_status::
	.ds	2			; child status carried into resume
kos_proc_gate_sp::
	.ds	8			; shadowed gate caller SP per depth
kos_proc_gate_latch::
	.ds	4			; shadowed gate caller latch per depth
kos_proc_gate_iff::
	.ds	4			; shadowed gate caller IFF per depth
kos_proc_gate_tmp::
	.ds	2
kos_proc_iff_tmp::
	.ds	1
kos_proc_latch_tmp::
	.ds	1
kos_proc_sp_tmp::
	.ds	2
; The resume's IX scratch; also the launch's stack top, read from
; the request and used before the child runs (never live together).
kos_proc_ix_tmp::
kos_proc_stack_top::
	.ds	2
kos_proc_bank::
	.ds	1
kos_proc_entry::
	.ds	2
; KOS_EXEC_MAX_DEPTH - 1 gate-frame save areas of KOS_EXEC_FRAME_SAVE
; bytes each (index i + 1 uses area i).  kos_proc_frames_end pins the
; exact size for mapcheck; KOS_EXEC_FRAME_SAVE is owned by
; kernel/include/process.h.
kos_proc_frames::
	.ds	144
kos_proc_frames_end::
