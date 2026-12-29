; Boot owns SP/IX/IFF. Applications retain no kernel stack across EXEC.
	.module process_launch
	.include "hardware.inc"
	.include "memory.inc"
	.include "map_ops.inc"

	.globl _kernel_syscall_body, _process_abort, __kos_mode_fault
	.globl kos_call_entry, kos_syscall_entry, kos_rt_vector_entry
	.globl kos_gate_stack_top, kos_gate_saved_context, kos_gate_exit_tail
	.globl kos_gate_result_a, kos_gate_result_c

	.include "view_layout.inc"
	.globl _process_running_pid, _process_home, _kos_dat_running
	.globl _kos_event_owner, _kos_event_in_handler, _kos_view_home
	.globl _kos_service_invoke, irq_saved_sp, irq_saved_context, irq_common_sp
	.globl irq_transition_stack_top, irq_resume_context
	.globl _process_poll, _input_work, _input_visit
	.globl _process_due, _process_forced, _process_peers, _process_input
	.globl process_ticks, process_kind
	.area _CODE

; Routine: _kernel_syscall_dispatch
; Purpose: the serialized C body owns request validation and gate results.
; Entry: system selected, RST30 gate stack, caller IFF.
; Exit: usual C result in memory. Clobbers SDCC caller scratch.
_kernel_syscall_dispatch::
	jp	_kernel_syscall_body

	.area _COMMON
; Routine: _kos_process_boot
; Purpose: retain the unique system launcher's C continuation.
; Entry: boot stack, system selected, root home and operands committed.
; Exit: returns after root exit with boot SP, IX and sampled IFF restored.
; Clobbers: main caller-scratch, alternate sets and IY across user execution.
; Stack: retain original CALL word. No user return occupies boot storage.
; Implementation walkthrough: repeat LD A,I across the IRQ race, mask, save
; the continuation before any push, then share the fresh-entry transition.
_kos_process_boot::
	ld	a,i
	jp	pe,boot_iff
	ld	a,i
	jp	pe,boot_iff
	ld	a,i
boot_iff:
	di
	ld	a,#0
	jp	po,boot_save
	inc	a
boot_save:
	ld	(boot_enabled),a
	ld	(boot_sp),sp
	ld	(boot_ix),ix
	jr	_kos_process_resume

; Routine: _kos_process_launch
; Purpose: consume fresh child operands from common storage.
; Entry: DI, system selected, boot saved or C dispatch fully unwound.
; Exit: child HL=0080h, SP=top-2, IFF enabled and trap below entry.
; An entry of zero enters the return trap directly with SP=top.
; Clobbers: AF, BC, DE, HL, SP. No register inheritance contract.
; Mapping: common execution across working selection. NMI never remaps.
; Implementation walkthrough:
;   1. Retire any page-zero loan on common SP. Check the program identity.
;   2. Select working before claiming the private stack and pushing words.
_kos_process_launch::
	; Phase 1: retire the old gate before child reuse.
	ld	sp,#kos_gate_stack_top
	KOS_MAP_CURRENT
	KOS_MAP_IS_SYSTEM
	jp	nz,__kos_mode_fault
	call	kos_dat_gate_close
	ld	a,(kos_proc_page0)
	KOS_MAP_PROGRAM_CHECK __kos_mode_fault
	; Phase 2: an NMI always sees a stack in the selected bank.
	KOS_MAP_APP
	ld	sp,(kos_proc_stack_top)
	ld	hl,#kos_process_return_trap
	push	hl
	ld	hl,(kos_proc_entry)
	ld	a,h			; zero: a killed process, RET to the trap
	or	l
	jr	z,1$
	push	hl
1$:
	ld	hl,#0x0080
	ei
	ret

; ----------------------------------------------------------------------
; Routine: kos_process_return_trap
; Purpose:
;   Convert raw program RET into process_exit(KOS_EFAULT).
; Entry:
;   Working child mapping, trap entered by RET on child stack (SP=top).
; Exit:
;   No return; teardown resumes parent or fatal mode fault handles anomaly.
; Clobbers:
;   AF/BC/HL/DE and child SP may be destroyed by teardown; no register
;   restoration contract to abandoned child, alternates/IY untouched locally.
; Stack:
;   DI then switch to common gate stack before selecting system or CALL.
; Mapping:
;   Common code/state execute across working-to-system selection.
; Interrupts:
;   DI masks IRQs; NMI remains possible and needs current common stack.
; Errors:
;   Unexpected process_abort return jumps to fatal mode fault.
; Callers:
;   Child entry RET through stack word installed by launch.
; Implementation walkthrough:
;   1. Mask IRQs and abandon child SP for common gate stack.
;   2. Select system and call fixed process-abort teardown; no child return.
; ----------------------------------------------------------------------
kos_process_return_trap::
	; Phase 1: mask and move to common stack before system selection.
	di
	ld	a,(kos_proc_page0)
	ld	sp,#kos_gate_stack_top
	KOS_MAP_SYSTEM
	; Phase 2: system teardown abandons this trap continuation.
	call	_process_abort
	jp	__kos_mode_fault	; process_abort does not return
; ----------------------------------------------------------------------
; Routine: _kos_process_resume
; Purpose: detach boot or a retired process, then select an eligible row.
; Entry: system bank, DI. No retained application gate or provider scope.
; Exit: dispatch user or boot. All registers scratch. NMI uses common SP.
; Walkthrough: discard the completed C stack before returning page zero.
; The fixed selector can borrow services only after the loan has closed.
_kos_process_resume::
	di
	ld	sp,#kos_gate_stack_top
	call	kos_dat_gate_close
	jp	process_choose
boot_return:
	; Phase 3: NMI can still use free space below the saved boot CALL.
	ld	ix,(boot_ix)
	ld	sp,(boot_sp)
	ld	a,(boot_enabled)
	or	a
	ret	z
	ei
	ret
kos_process_resume_end::

; Linked jump templates copied into each child page zero. They execute
; only in the child's vector slots, under the bank active at interruption.
_kos_process_page_zero_vector::
	.db	0xC3
	.dw	kos_syscall_entry
_kos_process_nmi_vector::
	.db	0xC3
	.dw	kos_rt_vector_entry

	.area _CODE

; The RST 20h channel-call template copied into each child's 0020h, kept
; in the nucleus so common does not grow. Only the copy executes.
_kos_process_rst20_vector::
	.db	0xC3
	.dw	kos_call_entry

	.area _COMMON_DATA

; Boot continuation and common cells shared across bank selection.
boot_sp:	.ds	2
boot_ix:	.ds	2
boot_enabled:	.ds	1
_kos_proc_stack_top::
kos_proc_stack_top::	.ds	2
_kos_proc_page0::
kos_proc_page0::	.ds	1
_kos_proc_entry::
kos_proc_entry::	.ds	2


	.area _CODE

; Routine: process_switch
; Purpose: switch from a completed return or acknowledged application IRQ.
; Entry: DI, system DATA5 home, empty gate SP, original AF/PC on private
; stack and the other 18 bytes on the IRQ transition stack.
; Exit: never returns here. Both register sets scratch after capture.
; Walkthrough: service the input latch before deciding whether to detach.
; A wake cannot shorten the current quantum. Copy registers directly, then
; actual mapping and active handler, before allowing policy to reuse the CPU.
process_switch::
	; Phase 1: no provider is active. Never enter policy on the ISR stack.
	call	process_probe
	ld	a,(_process_forced)
	or	a
	jr	nz,process_save
	ld	a,(process_ticks)
	cp	#3
	jp	c,irq_resume_context
	ld	hl,#_input_work
	ld	a,(_process_peers)
	or	(hl)
	jp	z,process_continue
process_save:
	; Phase 2: no intermediate register or whole-process copy.
	ld	a,(_process_running_pid)
	add	a,#0xa0
	ld	d,a
	ld	e,#PROC_REGS
	ld	hl,(irq_common_sp)
	ld	bc,#18
	ldir
	ld	hl,#irq_saved_sp
	ld	bc,#2
	ldir
	ld	a,(process_kind)
	ld	(de),a
	ld	e,#PROC_ACTUAL
	ld	hl,#KOS_DAT_WORKING
	ld	bc,#8
	ldir
	ld	e,#PROC_EVENT
	ld	hl,#_kos_event_in_handler
	ld	bc,#4
	ldir

; Routine: process_choose
; Purpose: dispatch from a complete save, boot or terminal boundary.
; Entry: system home, gate stack empty, DI. No provider or mapper calls live.
; Exit: fresh, resumed or boot continuation. All registers volatile locally.
; Walkthrough: consume the prior turn, then use service policy to choose
; a queue head. Recheck the tick latch under DI before interruptible idle.
; Bind the owner, home map, zone tops and active handler before exposing
; any working instruction. The running home copy survives DATA5 borrowers.
process_choose:
	; Phase 1: invalidate attribution before idle or a new owner.
	xor	a
	ld	(_kos_event_owner),a
	ld	(_process_forced),a
	ld	(process_ticks),a
process_select:
	ld	a,#0xfa
	call	_kos_service_invoke
	ld	a,d
	or	a
	jp	nz,__kos_mode_fault
	ld	a,e
	cp	#253
	jr	nz,process_selected
	; The prior register image and subscriptions are now stable.
	; Reuse the empty gate stack. IRQs charge age and record posts,
	; but cannot attribute a callback or dispatch a nested process.
	ld	a,#255
	ld	(_process_running_pid),a
	ei
	call	_input_visit
	di
	ld	a,#1
	ld	(_process_due),a
	call	process_probe
	jr	process_choose	; discard only the unowned quantum
process_selected:
	ld	(_process_running_pid),a
	cp	#254
	jp	z,process_drain
	cp	#255
	jr	nz,process_install
	; Phase 2: idle with a stable system mapping and no interrupted owner.
process_idle:
	ld	a,(_process_due)
	or	a
	jr	nz,process_awake
	ei
	halt
	di
process_awake:
	call	process_probe
	jr	z,process_idle
	jr	process_select
process_install:
	; Phase 3: record address A000h + 256 * slot. The previous cache
	; identity cannot remain valid while the running map is overwritten.
	inc	a
	ld	(_kos_event_owner),a
	xor	a
	ld	(KOS_DAT_CACHED+1),a
	call	_kos_view_home
	ld	a,(_process_running_pid)
	add	a,#0xa0
	ld	h,a
	ld	l,#PROC_HOME
	ld	de,#_process_home
	ld	(_kos_dat_running),de
	ld	bc,#8
	ldir
	ld	a,(_process_home)
	ld	(kos_proc_page0),a
	ld	(irq_saved_context),a
	ld	(kos_gate_saved_context),a
	ld	l,#PROC_EVENT
	ld	de,#_kos_event_in_handler
	ld	bc,#4
	ldir
	ld	l,#PROC_SP
	ld	e,(hl)
	inc	l
	ld	d,(hl)
	inc	l
	ld	a,(hl)
	or	a
	jr	nz,process_restore
	ld	(kos_proc_stack_top),de
	ld	l,#PROC_STATUS
	ld	e,(hl)
	inc	l
	ld	d,(hl)
	ld	(kos_proc_entry),de
	jp	_kos_process_launch
process_restore:
	; Phase 4: restore both banks and the exact foreground DAT. The common
	; gate scratch is stable through all future DATA5 copy-window loans.
	ld	(process_kind),a
	ld	(irq_saved_sp),de
	ld	l,#PROC_REGS
	ld	de,#irq_transition_stack_top-18
	ld	(irq_common_sp),de
	ld	bc,#18
	ldir
	ld	l,#PROC_ACTUAL
	ld	de,#kos_gate_image
	ld	bc,#8
	ldir
	; Recover the resident home identity only when all eight entries
	; agree. An open view or a borrowed DATA page must stay distinct.
	ld	hl,#kos_gate_image
	ld	de,#_process_home
	ld	b,#8
process_compare:
	ld	a,(de)
	cp	(hl)
	jr	nz,process_overlaid
	inc	hl
	inc	de
	djnz	process_compare
	ld	hl,#_process_home
	jr	process_load
process_overlaid:
	ld	hl,#kos_gate_image
process_load:
	KOS_DAT_LOAD_WORKING
	jp	irq_resume_context
process_drain:
	ld	a,#255
	ld	(_process_running_pid),a
	ld	hl,#0
	ld	(_kos_dat_running),hl
	ld	(KOS_DAT_CACHED),hl
	jp	boot_return
process_continue:
	xor	a
	ld	(process_ticks),a
	jp	irq_resume_context

; Routine: process_probe
; Purpose: consume a latched timer request at a safe service boundary.
; Entry: system mapping, gate SP, DI. Exit: unchanged SP, DAT, IFF. Z unless policy ran.
; Clobbers: caller scratch. No nested scheduler selection during the visit.
process_probe:
	ld	a,(_process_due)
	or	a
	ret	z
	xor	a
	ld	(_process_due),a
	; All provider and mapper stacks have unwound. The pending request
	; survives unsafe IRQs until here. An empty sample skips services.
	call	_process_poll
	or	a
	ret	z
	ld	e,a
	ld	d,#0
	ld	a,#0xf9
	call	_kos_service_invoke
	ld	a,d
	or	a
	jp	nz,__kos_mode_fault
	inc	a
	ret

; Routine: _kos_process_load_finish
; Purpose: abandon the completed load syscall before entering the launcher.
; Entry: DI, system selected, no outstanding scopes, real operands staged.
; Exit: no return. The common launcher retires the page-zero loan.
; Stack: discard the dispatcher return and saved ABI words. An NMI finds
; common writable stack space on either side of the reset.
; Mapping: no change before the jump. Clobbers SP only.
_kos_process_load_finish::
	ld	sp,#kos_gate_stack_top
	jp	_kos_process_launch
