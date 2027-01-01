; -----------------------------------------------------------------------------
; KonaOS JOY resident driver (drivers/joy, MOD module).
;
; The board's two controller latches behind the JOY protocol of
; abi/kos/protocol.h (class KOS_CLASS_JOY, instance 0, version
; KOS_PROTOCOL_VERSION), published as `/dev/input/joy/0` (object 0) and
; `/dev/input/joy/1` (object 1).  The IO controller loads each latch with
; its pad's ColecoVision byte; reads in E0h-FFh are the latches.  The IO
; board's U6 74HC138 wires only A0 (A1 and A2 are tied low), so an even
; port is pad 0 and an odd port pad 1: FCh is pad 0 and FFh pad 1 (the
; block's writes are the sound card's, drivers/sound).
;
;   KJOY_OP_READ  DE = the pad; one IN from its port, the byte in DE;
;   KJOY_OP_INFO  the pad count and each pad's port in DE and BC.
;
; The driver owns those two read ports and nothing else.  It keeps no
; state and does no decoding: the byte is delivered as the latch holds
; it, active low.  There is no init, no release notification and no
; event source.  The handler is the whole driver, in assembly ("abi":
; "register"), so it stays a few dozen hot bytes.
; -----------------------------------------------------------------------------

	.module joy_io
	.include "hardware.inc"

	.globl _joy_driver_dispatch

; abi/kos/protocol.h's numbers.
KJOY_PAD_MAX      = 2
KOS_JOY_EINVAL    = 0xFFFE		; -KOS_EINVAL

	.area _DRIVER_SMALL

; ----------------------------------------------------------------------
; Routine: _joy_driver_dispatch
;
; Purpose:
;   Channel-call handler: raw pad read and pad description.
; Entry:
;   The handler registers (drivers/include/driver.h): B = op, DE = the pad
;   for KJOY_OP_READ; A, C, HL, IX and IY are not used.
; Exit:
;   READ: HL = 0, DE = the latch byte (D = 0).  INFO: HL = 0, E = the pad
;   count, D = pad 0's port, BC = pad 1's port.  An unknown operation or a
;   pad above 1: HL = -KOS_EINVAL.  No state or IRQ ownership.
; Clobbers:
;   AF, BC, DE, HL.  IX and IY preserved.
; Stack:
;   None beyond the return; no SP switch.
; Mapping:
;   No DAT write.
; Interrupts:
;   No DI/EI; runs with the caller's IFF.
; ----------------------------------------------------------------------
_joy_driver_dispatch::
	ld	hl,#KOS_JOY_EINVAL
	ld	a,b
	or	a			; KJOY_OP_READ (0)
	jr	nz,joy_driver_info
	or	d
	ret	nz			; pad above 255
	ld	a,e
	cp	#KJOY_PAD_MAX
	ret	nc
	ld	c,#KOS_JOY0_PORT
	or	a
	jr	z,joy_driver_in
	ld	c,#KOS_JOY1_PORT
joy_driver_in:
	in	e,(c)			; the latch byte, as the controller set it
	ld	l,d			; D = 0
	ld	h,d
	ret
joy_driver_info:
	dec	a			; KJOY_OP_INFO (1)
	ret	nz
	ld	de,#(KOS_JOY0_PORT << 8) | KJOY_PAD_MAX
	ld	bc,#KOS_JOY1_PORT
	ld	l,a			; A = 0
	ld	h,a
	ret
