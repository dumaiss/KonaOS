; -----------------------------------------------------------------------------
; KonaOS libkos: the segment start hook, Zephyr-80 Mk2.
;
; crt0 calls kos_seg_start before main.  This member is the hook of a
; program without CODE segments: nothing to prepare.  The placer links a
; program with CODE segments without this member and defines the hook in
; its veneer module as a jump to kos_vcall_init (tools/exeplace.py).
; -----------------------------------------------------------------------------

	.module kos_segstart

	.globl kos_seg_start

	.area _CODE

kos_seg_start::
	ret
