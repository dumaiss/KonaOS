; -----------------------------------------------------------------------------
; Zephyr-80 processes image (test-only; tests/test_processes.py).
;
; The nucleus's process and memory code built for (the page allocator,
; the page copy, the view and activation operations, the launch gate, the
; process lifecycle, the page loader, the extended-memory family and the
; event syscalls) with the transition
; sources of the transitions image, around a bootstrap, a C syscall
; dispatcher (process_test_kernel.c) and one program.  The kernel launcher
; runs the program at depth 1; the tests drive every process from the
; simulator through the program's fragments: a syscall (p_call), the view
; vector (p_rst, RST 28h), a copy through plain pointers (p_copy), a
; return from the entry (p_ret) and an event delivery (p_event, the
; trampoline a test's subscription row names).
;
; Physical pages (system DAT after boot):
;
;   0 80h  the system page-0 image (a copy of ROM page 0)
;   1 81h  kernel code (_CODE, 2000h)
;   2 82h  kernel code (4000h) and the ISR stack (5F00h)
;   3 83h  process policy (6000h)
;   4 84h  XMEM manager code and IRQ init (9F00h)
;   5 --   the source copy window
;   6 --   the destination copy window
;   7 FFh  common and kernel DATA at EF30h below IRQ state
;
; The nucleus's pages (80h-84h, FFh) are reserved from process_test_nucleus;
; every other SRAM page is the allocator's.  ROM page 0 holds the reset
; view, the low stubs, the program (0100h) and the bootstrap (1000h).
; -----------------------------------------------------------------------------

	.module	process_test
	.include "hardware.inc"
	.include "memory.inc"
	.include "irq.inc"
	.include "map_ops.inc"

	.globl	_irq_arch_init
	.globl	_process_test_main
	.globl	kos_syscall_entry, _kos_process_page_zero_vector
	.globl	s__COMMON_DATA, l__COMMON_DATA, s__DATA, l__DATA
	.globl	s__INITIALIZER, l__INITIALIZER, s__INITIALIZED

P_BSS		= 0x0100	; the program's BSS after its image

	.area	_CODE
	.area	_HOME
	.area	_INITIALIZER
	.area	_GSINIT
	.area	_GSFINAL
	.area	_DATA
	.area	_INITIALIZED
	.area	_PROG
	.area	_BOOT
	.area	_COMMON
	.area	_COMMON_DATA

; ---- ROM page 0: the reset view and the low stubs --------------------------

	.area	_PROCESS_TEST_LOW (ABS)
	.org	0x0000
	di
	jp	boot

	.org	KOS_NMI_ENTRY
	jp	KOS_RT_VECTOR

; ---- the program (0100h of its own page 0; its bytes are ROM page 0's) ----

	.area	_PROG
p_entry::				; HL = the startup block
	jr	p_idle
p_idle::
	jr	p_idle
p_call::				; the registers are the syscall's
	rst	0x30
p_return::
	jr	p_return
p_rst::					; HL (and E) = the view operation's operands
	rst	0x28
p_rst_done::
	jr	p_rst_done
p_copy::				; HL -> DE, BC bytes, plain pointers
	ldir
p_copy_done::
	jr	p_copy_done
p_ret::					; at the entry's SP: return from the entry
	ret
p_event::				; an event's trampoline: SP = the frame
	jr	p_event
p_end::

; ---- the bootstrap (ROM page 0, 1000h) --------------------------------------

	.area	_BOOT
; Pass mode, no RAM: program both banks with B = 0 (A15-clear entry writes), map,
; copy ROM pages into SRAM through entry 1 (source) and entry 2
; (destination), then the final images.  The last loop remaps entry 0
; from ROM page 00h to its SRAM copy under the running code.
boot:
	ld	hl,#boot_image
	ld	c,#0
boot_entry:
	ld	a,(hl)
	ld	b,#0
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
	KOS_DAT_SET 1
	inc	hl
	ld	a,(hl)
	KOS_DAT_SET 2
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
	ld	b,#0
	out	(c),a
	inc	hl
	inc	c
	ld	a,c
	cp	#2 * KOS_DAT_ENTRIES
	jr	nz,boot_final_entry
	jp	t_start

boot_image::
	.db	0x00, 0x01, 0x81, 0x83, 0x84, 0x85, 0x86, 0xFF
	.db	0x00, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0xFF
copy_table::
	.db	0x01, 0x81		; kernel code, 2000h
	.db	0x02, 0x82		; kernel code, 4000h
	.db	0x03, 0x83		; IRQ init, 7F00h
	.db	0x04, 0x84		; fixture policy, 8000h
	.db	0x06, 0x86		; manager metadata
	.db	0x0B, 0x8B		; independent manager CODE pair
	.db	0x0C, 0x8C
	.db	0x07, 0xFF		; common
	.db	0x00, 0x80		; the system page-0 image
	.db	0xFF
; Working bank: a placeholder (the system image); the first launch loads
; the program's image.
final_image::
	.db	0x80, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0xFF
	.db	0x80, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0xFF

; ---- kernel data the build provides (system bank) ----------------------------

	.area	_CODE
; The nucleus's SRAM pages (pages.h kos_pages_init), 00h-terminated.
_process_test_nucleus::
	.db	0x80, 0x81, 0x82, 0x83, 0x84, 0x86, 0x8B, 0x8C, 0xFF, 0x00
; The program (kernel/include/process.h struct process_program).
_process_test_program::
	.db	0x00			; ROM page
	.dw	p_entry			; offset in it: linked at its own 0100h
	.dw	p_end - p_entry		; image bytes
	.dw	P_BSS
	.dw	p_entry

; ---- common: start, RT handler, test state ----------------------------------

	.area	_COMMON

t_start::
	ld	sp,#KOS_STACK_INIT_SP
	; The mirrors, after the boot's OUTs (architecture 2.7.6: no NMI
	; before the bootstrap has a RAM stack).  The working bank holds no
	; process image.
	ld	hl,#final_image
	ld	de,#KOS_DAT_SYSTEM
	ld	bc,#2 * KOS_DAT_ENTRIES
	ldir
	ld	a,#KOS_DAT_CTL_SYSTEM
	ld	(KOS_DAT_CONTROL),a
	ld	hl,#0
	ld	(KOS_DAT_CACHED),hl
	ld	hl,#s__COMMON_DATA
	ld	bc,#l__COMMON_DATA
	call	t_zero
	; The one initialized cell of _COMMON_DATA (launch.asm): the 0030h
	; vector exec copies into every page zero.
	ld	a,#0xC3
	ld	(_kos_process_page_zero_vector),a
	ld	hl,#kos_syscall_entry
	ld	(_kos_process_page_zero_vector + 1),hl
	ld	hl,#0xC000
	ld	bc,#0x2000
	call	t_zero
	ld	hl,#s__DATA
	ld	bc,#l__DATA
	call	t_zero
	ld	bc,#l__INITIALIZER
	ld	a,b
	or	c
	jr	z,t_start_init
	ld	hl,#s__INITIALIZER
	ld	de,#s__INITIALIZED
	ldir
t_start_init:
	call	_irq_arch_init
	di
	call	_process_test_main
_t_launcher_done::
	jr	_t_launcher_done

; HL = start, BC = length (may be 0).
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

; The isolated fixture owns no driver table or dynamic CODE provider.
; Both namespace and record windows use real mirror-first DAT writes.
; Fixed fixture gate. Manager CODE is linked at 16000h in ROM,
; executed at 6000h. Policy has no live pointers in the displaced pair.
_fixture_manager::
	or	a
	jr	z,fixture_policy
	ld	a,#0x8B
	KOS_DAT_SET 3
	ld	a,#0x8C
	KOS_DAT_SET 4
	ret
fixture_policy:
	ld	a,#0x83
	KOS_DAT_SET 3
	ld	a,#0x84
	KOS_DAT_SET 4
	ret
_kos_map_data5::
	KOS_DAT_SET 5
	ret
_kos_map_data6::
	KOS_DAT_SET 6
	ret
_irq_dispatch::
_early_console_init::
	ret
; The channel-call entry a child's RST 20h vector names: this image links
; no channel-call core, and its programs make no channel call.
kos_call_entry::
	scf
	ld	a,#0x03			; KOS_ENODEV
	ret
_panic::
	ld	(t_panic),hl
	halt

	.area	_COMMON_DATA
t_rt_count::
	.ds	2
t_panic::
	.ds	2

; The RT vector: the test owns the real-time interrupt.
	.area	_PROCESS_TEST_RT (ABS)
	.org	KOS_RT_VECTOR
kos_rt_vector_entry::
	jp	t_rt_tick
	.org	KOS_RT_IDLE
	retn
