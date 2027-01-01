; -----------------------------------------------------------------------------
; KonaOS Zephyr-80 bootstrap, common boot entry and C runtime setup
; (architecture 2.7.5, 2.7.6; docs/boot.md section 10).
;
; Reset enters pass mode with ROM executing and no writable stack. Program
; the boot DAT, enable mapping while ROM page 00h remains visible and copy
; the generated ROM/SRAM page pairs through windows 5 and 6. Build the
; initial low vectors in SRAM and transfer into common.
;
; Common setup establishes the lasting system and working DAT mirrors and
; a writable stack before the first call. The ROM copy table comes from
; the image placement declaration. The runtime clears each linked DATA
; run under its declared map and restores the pre-service CODE and manager
; metadata aperture before boot preparation.
;
; Pass-mode mirror stores have no effect until SRAM is visible. Common
; startup repeats each final write mirror first. IRQs stay masked and the
; IOC keeps the RT source stopped until the boot stack exists.
; -----------------------------------------------------------------------------

	.module start
	.include "hardware.inc"
	.include "memory.inc"
	.include "irq.inc"
	.include "map_ops.inc"

	.area _CODE
	.area _HOME
	.area _INITIALIZER
	.area _GSINIT
	.area _GSFINAL
	.area _DATA
	.area _INITIALIZED
	.area _WINDOW
	.area _WINDOW_DATA
	.area _COMMON
	.area _COMMON_DATA

	.globl _kernel_main
	.globl _kernel_boot_prepare, _kos_boot_inputs
	.globl kos_system_stack_bottom, kos_system_stack_top
kos_system_stack_bottom = KOS_IRQ_STACK_TOP
kos_system_stack_top = KOS_STACK_INIT_SP
	.globl _early_console_init
	.globl _panic
	.globl s__DATA, l__DATA
	.globl s__WINDOW_DATA, l__WINDOW_DATA
	.globl s__SERVICES_DATA, l__SERVICES_DATA
	.globl s__LOADER_DATA, l__LOADER_DATA
	.globl s__INITIALIZER, l__INITIALIZER
	.globl s__INITIALIZED

; ---- ROM page 00h: the reset view ------------------------------------------

	.area _SYSTEM_BOOT (ABS)
	.org	0x0000

; ----------------------------------------------------------------------
; Routine: reset@0x0000
; Purpose:
;   Fixed reset entry, stackless ROM handoff.
; Entry:
;   CPU reset/pass mapping; IOC RT clock stopped.
; Exit:
;   JP boot_pass with IRQs masked.
; Clobbers:
;   IFF1/IFF2; no general registers written.
; Stack:
;   No push/call; no writable RAM required.
; Mapping:
;   Pass-mode ROM 0000h must contain this vector.
; Interrupts:
;   DI does not mask NMI; RT source remains stopped until a stack exists.
; Implementation walkthrough:
;   1. Mask IRQs at reset. 2. Tail-jump into the stackless DAT/copy
;   bootstrap; no return or cleanup.
; ----------------------------------------------------------------------
	; Phase 1: mask IRQs without touching a nonexistent RAM stack.
	di
	; Phase 2: continue stackless bootstrap in the reset ROM view.
	jp	boot_pass

; tools/pack_image.py writes the image header at KOS_IMAGE_HEADER
; (memory.inc), between the vectors and boot_pass.

; The NMI entry of the boot view (architecture 2.7.3).
	.org	KOS_NMI_ENTRY

; ----------------------------------------------------------------------
; Routine: nmi@KOS_NMI_ENTRY
; Purpose:
;   Fixed NMI forwarding entry copied to page-zero images.
; Entry:
;   CPU NMI entry already pushed PC on the interrupted stack.
; Exit:
;   JP KOS_RT_VECTOR; owner/idle path ultimately RETN.
; Clobbers:
;   No general register or flag change in this JP.
; Stack:
;   Interrupted writable stack must accept the CPU PC push; no local push.
; Mapping:
;   Vector and EF08h target must remain executable in current mapping.
; Interrupts:
;   NMI acceptance manages IFF; this stub does not DI/EI or remap. Boot
;   relies on stopped RT source before stack setup.
; Implementation walkthrough:
;   1. Preserve hardware NMI entry state by doing no local work. 2. Forward
;   to the common RT vector; returning/RETN belongs to that target.
; ----------------------------------------------------------------------
	; Phase 1: forward hardware-owned NMI state; common target owns RETN.
	jp	kos_rt_vector_entry

	.org	KOS_PAGE_ZERO_END

; Macro: BOOT_MAP
; Read the 16 DAT page bytes from table and write each mirror before its OUT.
; The table and CPU fetch backing survive through the loop. Before writable
; RAM, the initial pass-mode stores have no effect. No stack or IFF changes.
	.macro BOOT_MAP table,loop_label
	ld	hl,#table
	ld	de,#KOS_DAT_SYSTEM
	ld	bc,#0
loop_label:
	ld	a,(hl)
	ld	(de),a
	out	(c),a
	inc	hl
	inc	e
	inc	c
	ld	a,c
	cp	#16
	jr	nz,loop_label
	.endm

; Macro: BOOT_IMAGE_MAP
; BOOT_MAP for the reset view. A table byte below 80h is a page of this
; image, counted from its first page, and register I is added to it. SRAM
; pages are absolute. The boot loader enters with I = the first page of the
; image; reset clears I, so an image at flash page 0 needs no loader.
	.macro BOOT_IMAGE_MAP table,loop_label
	ld	hl,#table
	ld	de,#KOS_DAT_SYSTEM
	ld	bc,#0
loop_label:
	ld	a,i
	bit	7,(hl)
	jr	z,.+3
	xor	a,a
	add	a,(hl)
	ld	(de),a
	out	(c),a
	inc	hl
	inc	e
	inc	c
	ld	a,c
	cp	#16
	jr	nz,loop_label
	.endm

; ----------------------------------------------------------------------
; Routine: boot_pass
; Purpose:
;   Install DAT from ROM, copy SRAM image and form system page zero.
; Entry:
;   Reset DI; pass mapping, no stack, RT clock stopped, I = 0. Or from the
;   boot loader: mapped system context, entry 0 = the first page of this
;   image, entry 7 = SRAM, I = that page.
; Exit:
;   JP boot_common_entry after nucleus/common copies and page-zero stubs
;   exist.
; Clobbers:
;   AF, BC, DE, HL and alternate BC/DE/HL via EXX. IX/IY and alternate AF
;   untouched.
; Stack:
;   No CALL/PUSH/POP; not an ordinary returning routine.
; Mapping:
;   Boot entry0 remains ROM across enabling system mapping. Copy windows5/6
;   may change; common7 becomes copied SRAM.
; Interrupts:
;   IRQ stays masked; NMI source must remain stopped. Pass-mode mirror
;   stores hit ROM and are intentionally ineffective.
; Implementation walkthrough:
;   1. Load all 16 DAT entries and select mapped system context without
;   hiding ROM entry0. 2. Walk sentinel ROM/SRAM page pairs and copy each
;   full page with EXX retaining the list cursor. 3. Zero low system-page0
;   bytes, copy RST30/NMI stubs and tail-jump to copied common code. No
;   recoverable error path or rollback.
; ----------------------------------------------------------------------
boot_pass:
	; Phase 1: load both contexts while the instruction stream stays in ROM.
	BOOT_IMAGE_MAP kos_boot_pass_dat,boot_pass_entries
	ld	a,#KOS_DAT_CTL_SYSTEM
	KOS_DAT_SELECT
	; Mapped, system bank: entry 7 is the SRAM common page.
	; Phase 2: copy the generated ROM/SRAM pairs through the two windows.
	ld	hl,#kos_boot_copies
boot_copy:
	ld	a,(hl)
	cp	#0xFF
	jr	z,boot_page0
	ld	d,a
	ld	a,i
	add	a,d
	KOS_DAT_SET KOS_DAT_COPY_SRC_ENTRY
	inc	hl
	ld	a,(hl)
	KOS_DAT_SET KOS_DAT_COPY_DST_ENTRY
	inc	hl
	exx
	ld	hl,#KOS_DAT_COPY_SRC_BASE
	ld	de,#KOS_DAT_COPY_DST_BASE
	ld	bc,#KOS_DAT_PAGE_SIZE
	ldir
	exx
	jr	boot_copy
	; Phase 3: construct low RAM stubs before abandoning ROM entry zero.
boot_page0:
	; The common page is SRAM now: keep where this image is.
	ld	a,i
	ld	(_kos_image_first),a
	ld	a,(KOS_IMAGE_HEADER + KOS_IMAGE_PAGES)
	ld	(_kos_image_pages),a
	ld	a,#KOS_SYSTEM_PAGE0
	KOS_DAT_SET KOS_DAT_COPY_DST_ENTRY
	ld	hl,#KOS_DAT_COPY_DST_BASE
	ld	de,#KOS_DAT_COPY_DST_BASE + 1
	ld	bc,#KOS_PAGE_ZERO_END - 1
	ld	(hl),#0
	ldir
	ld	hl,#0x0030
	ld	de,#KOS_DAT_COPY_DST_BASE + 0x0030
	ld	bc,#3
	ldir
	ld	hl,#KOS_NMI_ENTRY
	ld	de,#KOS_DAT_COPY_DST_BASE + KOS_NMI_ENTRY
	ld	bc,#3
	ldir
	jp	boot_common_entry

; The boot DAT.  System bank: image pages 00h-04h (00h runs this
; code across the MAP_ENABLE write), the first copy pair in the windows,
; the SRAM common page.  Working bank: the final placeholder.
kos_boot_pass_dat::
	.db	0x00, 0x01, 0x02, 0x03, 0x04
	.db	0x01, KOS_NUCLEUS_FIRST_PAGE, KOS_COMMON_PAGE
	.db	KOS_SYSTEM_PAGE0, KOS_NUCLEUS_FIRST_PAGE
	.db	KOS_NUCLEUS_FIRST_PAGE + 1, KOS_NUCLEUS_FIRST_PAGE + 2
	.db	KOS_NUCLEUS_FIRST_PAGE + 3, 0x00, 0x00, KOS_COMMON_PAGE

; The generated copy list contains ROM/SRAM pairs followed by FFh. Page
; zero is assembled from its low vectors separately by boot_page0.
kos_boot_copies::
	.include "boot-copies.inc"

	.area _COMMON_DATA
; The first page of the running image and its number of pages.
_kos_image_first::
	.ds	1
_kos_image_pages::
	.ds	1

; ---- common: the final DAT, the stack, the C runtime ------------------------

	.area _COMMON

; Macro: FINAL_ENTRY
; Final bootstrap/CRT expansion: n=entry, pg=physical page immediate; AF
; clobbered, no stack/alternate use. Store software mirror before OUT. Caller
; executes outside changed entry with IRQs masked; common bootstrap is safe
; before SP exists.
	.macro	FINAL_ENTRY n, pg
	ld	a,#pg
	KOS_DAT_SET n
	.endm

; ----------------------------------------------------------------------
; Routine: boot_common_entry
; Purpose:
;   Publish final mirrors/mapping, create common stack and start the kernel.
; Entry:
;   System mapped; common code copied; no usable caller frame.
; Exit:
;   Calls kernel_main; unexpected return panics and otherwise halts if panic
;   returns.
; Clobbers:
;   AF, BC, DE, HL plus callees; no general preservation contract at
;   startup.
; Stack:
;   Installs SP=KOS_STACK_INIT_SP only after common RAM/mapping exist.
; Mapping:
;   Runs in common while replacing entries0..15; boot metadata and CODE installed, working placeholder has no image identity.
; Interrupts:
;   IRQ remains masked until later initialization; boot RT source stopped.
; Implementation walkthrough:
;   1. Rewrite final system entries mirror-first from common. 2.
;   Invalidate/publish empty working identity and install placeholder
;   entries. 3. Select system, establish SP, initialize console and C data, then admit the
;   native bootstrap before starting services. Fatal return does not unwind startup.
; ----------------------------------------------------------------------
boot_common_entry:
	; Phase 1: invalidate the working identity before publishing its DAT.
	ld	hl,#0
	ld	(KOS_DAT_CACHED),hl
	; Phase 2: the generated seed preserves common while replacing both banks.
	BOOT_MAP kos_boot_final_dat,boot_final_entries
	ld	a,#KOS_DAT_CTL_SYSTEM
	KOS_DAT_SELECT
	; Phase 3: claim common stack only after mapping/mirrors are complete.
	ld	sp,#KOS_STACK_INIT_SP
	call	_early_console_init
	call	boot_crt0
	ld	hl,#_kos_boot_inputs
	call	_kernel_boot_prepare
	ld	a,d
	or	e
	jr	nz,boot_bindings_failed
	call	_kernel_main
	ld	hl,#boot_str_returned
	jr	boot_report_failure
boot_bindings_failed:
	ld	hl,#boot_str_bindings
boot_report_failure:
	call	_panic
boot_stop:
	di
	halt
	jr	boot_stop

	.area _COMMON_CONST
kos_boot_final_dat::
	.include "boot-seed.inc"

	.area _BOOT_CONST
boot_str_returned:
	.asciz	"kernel_main returned"
boot_str_bindings:
	.asciz	"native boot bindings refused"

	.area _COMMON
; ----------------------------------------------------------------------
; Routine: boot_crt0
; Purpose:
;   Initialize fixed and movable C data runs, then execute linked initializers.
; Entry:
;   Common stack and system context, IRQs masked.
; Exit:
;   Through boot_gsinit/GSFINAL returns to caller with boot CODE restored.
; Clobbers:
;   AF, BC, DE, HL; linked GSINIT fragments follow compiler initialization
;   convention.
; Stack:
;   Uses existing common stack; no SP replacement.
; Mapping:
;   Common code remaps entries 3–4 to clear each movable DATA run.
;   Initializer source and destination remain in fixed memory.
; Interrupts:
;   Caller owns masked boot state; no DI/EI here.
; Implementation walkthrough:
;   1. Zero fixed DATA and each movable run under its selected pages.
;   2. Restore boot CODE. 3. Copy the initialized run and enter GSINIT. Zero lengths skip stores; no allocation or rollback.
; ----------------------------------------------------------------------
boot_crt0:
	; Phase 1: zero core DATA and each admitted policy group's own storage.
	ld	hl,#s__DATA
	ld	bc,#l__DATA
	call	boot_zero
	FINAL_ENTRY 3, KOS_VFS_FIRST_PAGE
	FINAL_ENTRY 4, KOS_VFS_FIRST_PAGE+1
	ld	hl,#s__WINDOW_DATA
	ld	bc,#l__WINDOW_DATA
	call	boot_zero
	FINAL_ENTRY 3, KOS_SERVICES_FIRST_PAGE
	FINAL_ENTRY 4, KOS_SERVICES_FIRST_PAGE+1
	ld	hl,#s__SERVICES_DATA
	ld	bc,#l__SERVICES_DATA
	call	boot_zero
	FINAL_ENTRY 3, KOS_LOADER_FIRST_PAGE
	FINAL_ENTRY 4, KOS_LOADER_FIRST_PAGE+1
	ld	hl,#s__LOADER_DATA
	ld	bc,#l__LOADER_DATA
	call	boot_zero
	; Phase 2: restore the normal boot CODE window before startup.
	FINAL_ENTRY 3, KOS_LOADER_FIRST_PAGE
	FINAL_ENTRY 4, KOS_LOADER_FIRST_PAGE+1
	; Phase 3: copy initialized data, skipping empty run, then GSINIT.
	ld	bc,#l__INITIALIZER
	ld	a,b
	or	a,c
	jr	z,boot_crt0_init
	ld	de,#s__INITIALIZED
	ld	hl,#s__INITIALIZER
	ldir
boot_crt0_init:
	jp	boot_gsinit

; ----------------------------------------------------------------------
; Routine: boot_zero
; Purpose:
;   Zero a possibly empty linked data run.
; Entry:
;   HL=start, BC=length; writable visible span.
; Exit:
;   Empty returns without store; otherwise run is zeroed.
; Clobbers:
;   AF, BC, DE, HL; IX/IY and alternate sets untouched.
; Stack:
;   Existing common CALL frame, no stack switch.
; Mapping:
;   Caller keeps entire range visible across LDIR.
; Interrupts:
;   No IFF change; startup callers mask IRQs.
; ----------------------------------------------------------------------
boot_zero:
	ld	a,b
	or	a,c
	ret	z
	ld	(hl),#0
	dec	bc
	ld	a,b
	or	a,c
	ret	z
	ld	e,l
	ld	d,h
	inc	de
	ldir
	ret

	.area _GSINIT

; ----------------------------------------------------------------------
; Routine: boot_gsinit
; Purpose:
;   Linked C static-initializer execution chain.
; Entry:
;   JP from boot_crt0 with its return PC still on common stack.
; Exit:
;   Falls through linked _GSINIT fragments into _GSFINAL RET.
; Clobbers:
;   Generated fragments determine register effects; no standalone
;   preservation guarantee.
; Stack:
;   Consumes boot_crt0 caller frame only at GSFINAL RET.
; Mapping:
;   Fixed initializer run executes in system mapping; fragments require
;   initialized data and set0.
; Interrupts:
;   Startup IRQs masked; no enable in this entry.
; Implementation walkthrough:
;   1. Enter _GSINIT after explicit data zero/copy. 2. Execute linker-
;   ordered compiler fragments, not an empty local function. 3. _GSFINAL
;   supplies the single return to common boot continuation. No local
;   rollback.
; ----------------------------------------------------------------------
boot_gsinit:
	; Phase 1: enter the linked GSINIT chain after data initialization.
	; Phase 2: linker-ordered GSINIT fragments fall into this shared return.

	.area _GSFINAL
	ret

	.area _RT_VECTOR (ABS)
	.org KOS_RT_VECTOR
; Routine: kos_rt_vector_entry
; Forward an accepted NMI from a low vector under the interrupted map and
; stack. Runtime RT registration updates the linked JP operand. The idle
; route uses no registers or DAT changes.
kos_rt_vector_entry::
	jp	kos_rt_idle_entry
; Routine: kos_rt_idle_entry
; Return to the interrupted PC and restore IFF from IFF2. The CPU owns the
; saved PC on the interrupted stack. No local register or mapping changes.
kos_rt_idle_entry::
	retn
