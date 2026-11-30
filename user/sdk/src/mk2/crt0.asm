; -----------------------------------------------------------------------------
; KonaOS libkos: C runtime startup, Zephyr-80 Mk2.
;
; The shared crt0 (../crt0.asm) with the segment start hook: kos_seg_start
; runs before anything else, so a program with CODE segments has its view
; cache (mk2/vcall.asm kos_vcall_init) before main.
; -----------------------------------------------------------------------------

KOS_SEG_START = 1
	.include "../crt0.asm"
