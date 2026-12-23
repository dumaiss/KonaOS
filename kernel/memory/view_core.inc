; Shared tags and native gates. Capacities come from view_layout.inc.
SR_OPEN = 0x80
SR_CODE = 0x08
SR_HANDLER = 0x40
SR_COOKIE = 0x80
SR_EINVAL = 2
SR_EBUSY = 4
SR_ENOSPC = 6

; A = index; the linked-frame layout check admits only table placements that do not
; cross a low-byte boundary. Mode and the physical page inputs remain live.
	.macro SR_FRAME base
	add	a,a
	add	a,a
	add	a,#<base
	ld	l,a
	ld	h,#>base
	.endm

; Entry HL is a live return-word address. The linked foreground bounds
; are inclusive below and exclusive above. DE is scratch and HL is adjusted.
; Calls require storage for the return word even when admission will fail.
	.globl kos_system_stack_bottom, kos_system_stack_top
	.macro SR_STACK_RANGE margin, fail
	SR_STACK_BOUNDS kos_system_stack_bottom,kos_system_stack_top,margin,fail
	.endm

	.macro SR_STACK_BOUNDS bottom, top, margin, fail
	ld	de,#bottom + margin
	or	a
	sbc	hl,de
	jp	c,fail
	add	hl,de
	ld	de,#top - 1
	or	a
	sbc	hl,de
	jp	nc,fail
	.endm
