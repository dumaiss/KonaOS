; -----------------------------------------------------------------------------
; Executable-zone image: the kernel side (test-only;
; tests/test_transitions.py, the Exec classes).
;
; The kernel's transition sources assembled for (the syscall gate, page
; zero, the IRQ executive and its vectors, the event core, the mapping
; state) with the production view and activation operations
; (kernel/memory/view_ops.asm) and zone state (kernel/memory/
; view.c), and around them a bootstrap, a stub dispatcher (with
; EVENT_RETURN as kernel/event/event_syscall.c kos_event_return runs it,
; less the handler-view close, which tests/test_processes.py proves on
; the real body), a stub IRQ dispatcher that can post an event, an RT
; handler and a low-stack launch.  The
; program (xp_prog.asm, the SDK's vcall.asm and bcall.asm,
; xp_main.c and the overlays) is a separate link that the test places in
; SRAM before the boot runs; the test also writes the CODE view records the
; loader prepares (kernel/syscall/xmem.c kos_xmem_code_view).
;
; Physical pages:
;
;   system  0 40h  page-0 image                 working  8 50h  program page 0
;           1 41h  kernel code (_CODE 2000h)             9 51h  program page 1, stack
;           2 42h  kernel data (_DATA 4000h)            10 52h  (zone "story")
;           3 43h                                       11 53h  (zone "aux")
;           4 44h                                       12 54h  (zone "exec")
;           5 45h                                       13 55h
;           6 46h                                       14 56h
;           7 7Fh  common                               15 7Fh  common
;
; Segment pages: overlay A 60h-61h, B 62h-63h, C 64h; data objects 66h up.
; ROM pages 00h, 01h and 07h are the linked kernel; the boot copies them.
; -----------------------------------------------------------------------------

	.module	xp_kernel
	.include "hardware.inc"
	.include "memory.inc"
	.include "view_layout.inc"
	.include "irq.inc"
	.include "map_ops.inc"
	.include "platform/zephyr80/public/hardware.inc"

	.globl	kos_syscall_entry
	.globl	_irq_arch_init, _irq_arch_lock, _irq_active_source, irq_saved_context
	.globl	_kos_dat_running, _process_home, kos_view_entry
	.globl	_process_running_pid, _kos_event_owner
	.globl	_kos_view_tops, _kos_view_handler
	.globl	_kos_act_release_process
	.globl	_kos_event_table, _kos_event_maybe, _kos_event_in_handler
	.globl	_kos_event_frame, _kos_event_frame_context, _kos_event_context
	.globl	_kos_event_return_frame, _kos_event_pick, _kos_event_enter
	.globl	_kos_event_unwind
	.globl	s__COMMON_DATA, l__COMMON_DATA, s__DATA, l__DATA

SYS_EXIT	= 0x00	; {status:u16}: the teardown, then t_exited
SYS_SUM		= 0x01	; HL = w0 + w1 of the block, also stored at +4
SYS_SEG_INFO	= 0x26	; {segment, reserved, buffer}: the 12-byte record
SYS_EVENT_RETURN = 0x0E	; the handler's return
PROCESS_PID	= 1
SEG_STATE_LOADED = 1

	.area	_CODE
	.area	_DATA
	.area	_COMMON
	.area	_COMMON_DATA

; ---- ROM page 0: the reset view and the low stubs --------------------------

	.area	_XP_LOW (ABS)
	.org	0x0000
	di
	jp	boot

	.org	KOS_VIEW_VECTOR
	jp	kos_view_entry

	.org	KOS_NMI_ENTRY
	jp	KOS_RT_VECTOR

	.org	KOS_PAGE_ZERO_END
; As transitions_test: program both banks, copy the kernel's ROM pages into SRAM,
; then the final images.  The program's SRAM pages are the test's.
boot:
	ld	hl,#boot_image
	ld	c,#0
boot_entry:
	ld	a,(hl)
	ld	b,c
	out	(c),a
	inc	hl
	inc	c
	ld	a,c
	cp	#2 * KOS_DAT_ENTRIES
	jr	nz,boot_entry
	ld	bc,#KOS_DAT_CONTROL_PORT
	ld	a,#KOS_DAT_CTL_SYSTEM
	out	(c),a
	ld	hl,#copy_table
boot_copy:
	ld	a,(hl)
	cp	#0xFF
	jr	z,boot_final
	ld	bc,#KOS_DAT_SYSTEM_PORT + 1
	out	(c),a
	inc	hl
	ld	a,(hl)
	ld	bc,#KOS_DAT_SYSTEM_PORT + 2
	out	(c),a
	inc	hl
	exx
	ld	hl,#0x2000
	ld	de,#0x4000
	ld	bc,#KOS_DAT_PAGE_SIZE
	ldir
	exx
	jr	boot_copy
boot_final:
	ld	hl,#final_image
	ld	c,#0
boot_final_entry:
	ld	a,(hl)
	ld	b,c
	out	(c),a
	inc	hl
	inc	c
	ld	a,c
	cp	#2 * KOS_DAT_ENTRIES
	jr	nz,boot_final_entry
	jp	t_start

boot_image::
	.db	0x00, 0x01, 0x81, 0x83, 0x84, 0x85, 0x86, 0xFF
	.db	0x90, 0x91, 0x92, 0x93, 0x94, 0x95, 0x96, 0xFF
copy_table::
	.db	0x01, 0x81		; kernel code
	.db	0x07, 0xFF		; common
	.db	0x00, 0x80		; the system page-0 image
	.db	0xFF
final_image::
	.db	0x80, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0xFF
	.db	0x90, 0x91, 0x92, 0x93, 0x94, 0x95, 0x96, 0xFF

; ---- kernel code (system bank, 2000h) -------------------------------------

	.area	_CODE

_kernel_syscall_dispatch::
	ld	a,(_kos_syscall_number)
	or	a
	jp	z,sys_exit
	cp	#SYS_SUM
	jp	z,sys_sum
	cp	#SYS_SEG_INFO
	jp	z,sys_seg_info
	cp	#SYS_EVENT_RETURN
	jp	z,sys_event_return
sys_einval:
	ld	hl,#0
	ld	a,#2			; KOS_EINVAL
	jr	sys_error

sys_ok:
	ld	(_kos_syscall_result_hl),hl
	xor	a
	ld	(_kos_syscall_result_a),a
	ld	(_kos_syscall_result_c),a
	ret

sys_error:
	ld	(_kos_syscall_result_hl),hl
	ld	(_kos_syscall_result_a),a
	ld	a,#1
	ld	(_kos_syscall_result_c),a
	ret

sys_sum:
	ld	hl,(_kos_syscall_args)
	ld	e,(hl)
	inc	hl
	ld	d,(hl)
	inc	hl
	ld	a,(hl)
	inc	hl
	ld	h,(hl)
	ld	l,a
	add	hl,de
	ex	de,hl
	ld	hl,(_kos_syscall_args)
	ld	bc,#4
	add	hl,bc
	ld	(hl),e
	inc	hl
	ld	(hl),d
	ex	de,hl
	jr	sys_ok

; SEG_INFO's record (kernel/syscall/xmem.c kos_seg_info) from the
; test-armed t_seginfo row {kind, view} of the segment (kind 0: no such
; segment, EINVAL): size, handle, zone and base are 0 here.  The buffer is
; in the caller's page 0, system entry 0 during the crossing.
sys_seg_info:
	ld	hl,(_kos_syscall_args)
	ld	a,(hl)			; the segment
	inc	hl
	inc	hl
	ld	e,(hl)
	inc	hl
	ld	d,(hl)			; DE = the buffer
	cp	#9
	jr	nc,sys_einval
	add	a,a
	add	a,#<t_seginfo
	ld	l,a
	adc	a,#>t_seginfo
	sub	l
	ld	h,a
	ld	a,(hl)			; the kind
	or	a
	jr	z,sys_einval
	inc	hl
	ld	c,(hl)			; the view
	ex	de,hl
	ld	b,#12
seg_zero:
	ld	(hl),#0
	inc	hl
	djnz	seg_zero
	ld	de,#-12
	add	hl,de
	inc	hl
	inc	hl
	ld	(hl),a			; +2 kind
	inc	hl
	ld	(hl),#SEG_STATE_LOADED	; +3 state
	inc	hl
	inc	hl
	inc	hl
	inc	hl
	ld	(hl),c			; +7 view
	ld	hl,#0
	jr	sys_ok

; Exit: the status, then the teardown's first step (kernel/syscall/xmem.c
; kos_view_release_process: the activations before the views and
; objects), then the image parks in t_exited.
sys_exit:
	ld	hl,(_kos_syscall_args)
	ld	e,(hl)
	inc	hl
	ld	d,(hl)
	ld	(t_exit_status),de
	ld	hl,#t_exit_count
	inc	(hl)
	ld	a,(KOS_DAT_SYSTEM + 6)
	push	af
	ld	a,(_kos_view_page)
	KOS_DAT_SET 6
	ld	a,(_process_running_pid)
	call	_kos_act_release_process
	pop	af
	KOS_DAT_SET 6
	di
	jp	t_exited

; kos_event_return (kernel/event/event_syscall.c) for the one process.
sys_event_return:
	call	_irq_arch_lock
	xor	a
	ld	(_kos_event_in_handler),a
	call	_kos_event_return_frame
	ld	(_kos_event_frame),de
	ld	a,(_kos_event_frame_context)
	ld	(_kos_event_context),a
sys_event_again:
	call	_kos_event_pick
	ld	a,d
	or	e
	jr	z,sys_event_unwind
	call	_kos_event_enter
sys_event_unwind:
	ld	hl,(_kos_event_frame)
	jp	_kos_event_unwind

; The IRQ executive's dispatcher (kernel/irq/irq.c's role): count the
; source; CTC3 posts row 0's event while t_post_on_irq is set
; (event_post, kernel/event/event.c's role).
_irq_dispatch::
	ld	a,(_irq_active_source)
	ld	e,a
	ld	d,#0
	ld	hl,#t_irq_count
	add	hl,de
	inc	(hl)
	cp	#3
	ret	nz
	ld	a,(t_post_on_irq)
	or	a
	ret	z
	ld	hl,(_kos_event_table + 2)
	inc	hl
	ld	(_kos_event_table + 2),hl
	ld	a,#1
	ld	(_kos_event_maybe),a
	ret

	.area	_DATA
_kos_syscall_number::
	.ds	1
_kos_syscall_args::
	.ds	2
_kos_syscall_result_a::
	.ds	1
_kos_syscall_result_c::
	.ds	1
_kos_syscall_result_hl::
	.ds	2
; The process lifecycle's state the mapping bodies read.
_kos_view_page::	.ds 1
_process_running_pid::
	.ds	1

; ---- common: start, launch, RT handler, images, test state -----------------

	.area	_COMMON

t_start::
	ld	sp,#KOS_STACK_INIT_SP
	ld	hl,#final_image
	ld	de,#KOS_DAT_SYSTEM
	ld	bc,#2 * KOS_DAT_ENTRIES
	ldir
	ld	a,#KOS_DAT_CTL_SYSTEM
	ld	(KOS_DAT_CONTROL),a
	ld	hl,#s__COMMON_DATA
	ld	bc,#l__COMMON_DATA
	call	t_zero
	ld	hl,#s__DATA
	ld	bc,#l__DATA
	call	t_zero
	ld	hl,#final_image + KOS_DAT_ENTRIES
	ld	de,#_process_home
	ld	bc,#KOS_DAT_ENTRIES
	ldir
	ld	hl,#_process_home
	ld	(KOS_DAT_CACHED),hl
	ld	(_kos_dat_running),hl
	ld	a,#0x8F
	ld	(_kos_view_page),a
	ld	a,#PROCESS_PID
	ld	(_process_running_pid),a
	inc	a
	ld	(_kos_event_owner),a
	ld	hl,#0xA000 + 256 * PROCESS_PID + PROC_TOP
	ld	(_kos_view_tops),hl
	ld	hl,#_kos_event_in_handler
	ld	(_kos_view_handler),hl
	call	_irq_arch_init
	di
	xor	a
	out	(KOS_CTC0_PORT),a
	ld	a,(t_ctc3_constant)
	or	a
	jr	z,t_start_launch
	ld	b,a
	ld	a,#KOS_CTC2_CONTROL_TIMER
	out	(KOS_CTC3_PORT),a
	ld	a,b
	out	(KOS_CTC3_PORT),a
t_start_launch:
	ld	a,(KOS_DAT_WORKING)
	KOS_MAP_RESTORE
; The launch (spec A6): SP = the request's stack_top, the raw-return
; trap, then the entry; RET enters with SP = top - 2.
t_launch::
	ld	sp,(t_launch_top)
	ld	hl,#t_return_trap
	push	hl
	ld	hl,(t_launch_entry)
	push	hl
	ld	hl,#0x0080
	ei
	ret

; A raw entry return: off the program stack before the bank changes, then
; the fault exit (launch.asm kos_process_return_trap's shape).
t_return_trap::
	di
	ld	(t_trap_sp),sp
	ld	sp,#t_trap_stack_top
	ld	hl,#t_trap_count
	inc	(hl)
	KOS_MAP_SYSTEM
t_exited::
	jr	t_exited

t_zero:
	ld	a,b
	or	c
	ret	z
	ld	(hl),#0
	inc	hl
	dec	bc
	jr	t_zero

; The RT owner's handler: two bytes of stack, no mapping change.
t_rt_tick::
	push	hl
	ld	hl,(t_rt_count)
	inc	hl
	ld	(t_rt_count),hl
	pop	hl
	retn

_early_console_init::
	ret
_panic::
	ld	(t_panic),hl
	halt

; The configuration the tests patch into the ROM image.
t_ctc3_constant::
	.db	0
t_launch_top::
	.dw	0x4000
t_launch_entry::
	.dw	0x0100

	.area	_COMMON_DATA
; SEG_INFO's {kind, view} per segment id 0-8 (kind 0: none), test-armed.
t_seginfo::
	.ds	2 * 9
t_post_on_irq::
	.ds	1
t_irq_count::
	.ds	7
t_rt_count::
	.ds	2
t_panic::
	.ds	2
t_exit_status::
	.ds	2
t_exit_count::
	.ds	1
t_trap_count::
	.ds	1
t_trap_sp::
	.ds	2
t_trap_stack::
	.ds	8
t_trap_stack_top::

; The RT vector: the test owns the real-time interrupt.
	.area	_XP_RT (ABS)
	.org	KOS_RT_VECTOR
	jp	t_rt_tick
	.org	KOS_RT_IDLE
	retn


; The isolated transition proof owns one wired program and no ready queue.
; Fail closed if the real IRQ gate attempts to schedule a second owner.
	.area	_CODE
process_switch::
	di
	halt
	.area	_COMMON_DATA
kos_proc_page0::	.ds	1
