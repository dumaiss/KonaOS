	.module p3_c1
	.include "hardware.inc"
	.include "memory.inc"
	.include "map_ops.inc"
	.include "view_layout.inc"

	.globl sr_system_bootstrap, sr_views, sr_code_enter, sr_code_leave
	.globl sr_map_code, _kos_pages_init, irq_ctc0_stub, kos_view_entry, kos_gate_stack_top

	.area _C1_LOW (ABS)
	.org KOS_VIEW_VECTOR
	jp	kos_view_entry
	.org KOS_NMI_ENTRY
	jp	c1_nmi

	.area _CODE
c1_reset::
	ld	hl,#c1_reserved
	call	_kos_pages_init
	ld	hl,#c1_bindings
	ld	de,#c1_objects
	call	sr_system_bootstrap
c1_stop::
	halt

; Identical measured outer CODE call boundary and instruction sequence.
c1_round::
	ld	hl,(c1_payload)
	call	c1_round_call
c1_round_done::
	halt
c1_round_call:
	exx
	ld	hl,(KOS_DAT_SYSTEM + 3)
	push	hl
	ld	de,(sr_views + KOS_VIEW_PAGES)
	ld	c,#1
	scf
	ex	af,af'
	call	sr_code_enter
	jr	c,c1_round_error
	exx
	call	c1_body
	exx
	pop	de
	scf
	ex	af,af'
	call	sr_code_leave
	exx
	ret
c1_round_error:
	pop	de
	exx
	ret

; Test IRQ peer forces its CODE pair and restores physical predecessor pages.
; The runner captures the actual pre-OUT pages in the mirror/writer gap.
_irq_dispatch::
	ld	a,(c1_irq_count)
	inc	a
	ld	(c1_irq_count),a
	ld	bc,#3
	ld	hl,#c1_irq_force
	ld	d,#4
1$:
	ld	a,(hl)
	out	(c),a
	inc	hl
	inc	c
	dec	d
	jr	nz,1$
	ld	c,#3
	ld	hl,#c1_irq_restore
	ld	d,#4
2$:
	ld	a,(hl)
	out	(c),a
	inc	hl
	inc	c
	dec	d
	jr	nz,2$
	ret
c1_irq_force:
	.db	0xB6,0xB7,0xB8,0xB9

_process_current_pid::
	ld	a,(_process_running_pid)
	ret
_kos_syscall_block_ok::
_kos_syscall_buffer_ok::
	ld	a,#1
	ret
_kos_syscall_error::
	ld	(c1_sys_status),a
	ret
_kos_syscall_success::
	ld	(c1_sys_result),hl
	xor	a
	ld	(c1_sys_status),a
	ret

	.area _COMMON
_kos_event_syscall_exit::
_kos_event_irq_exit::
	ret
c1_working::
	ld	sp,#kos_gate_stack_top
	KOS_MAP_APP
	ld	sp,#0x6000
c1_working_done::
	halt
c1_system::
	KOS_MAP_SYSTEM
c1_system_done::
	halt
c1_nmi::
	retn
_kernel_syscall_dispatch::
_early_console_init::
_panic::
	halt

	.area _C1_PEER
c1_body::
	ld	a,(hl)
	ld	(c1_marker),a
	ret

	.area _C1_STACK
c1_stack_guard_low::
	.ds	2
kos_system_stack_bottom::
	.ds	1024
kos_system_stack_top::
c1_stack_guard_high::
	.ds	2

	.area _DATA
c1_payload::
	.ds	2
c1_marker::
	.ds	1
c1_irq_count::
	.ds	1
c1_irq_restore::
	.ds	4
c1_bindings::
	.ds	2 + SR_PINNED_MAX * KOS_VIEW_SIZE
c1_objects::
	.ds	SR_BOOT_OBJECTS * SR_OBJECT_SIZE
c1_reserved::
	.ds	129
c1_request::
	.ds	SR_REQUEST_SIZE
c1_owner::
	.ds	2
c1_buffer::
	.ds	32
c1_sys_result::
	.ds	2
c1_sys_status::
	.ds	1
_process_running_pid::
	.db	1
_kos_event_in_handler::
	.ds	1
_kos_caller_map::
	.ds	8
_kos_syscall_result_a::
	.ds	1
_kos_syscall_result_c::
	.ds	1
_kos_syscall_args::
	.ds	2
_kos_syscall_number::
	.ds	1
_kos_syscall_result_hl::
	.ds	2
_kos_user_copy_staging::
	.ds	64
_kos_view_page::	.ds 1


; This image never admits a process. Keep the scheduling owner absent.
	.area _CODE
process_switch::
	di
	halt

	.globl sr_map_data6
_kos_map_data6::
	ld	e,a
	jp	sr_map_data6

	.area _COMMON_DATA
_kos_event_owner::	.ds	1
kos_proc_page0::	.ds	1
_kos_event_maybe::	.ds	1
