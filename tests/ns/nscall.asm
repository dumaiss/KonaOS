; -----------------------------------------------------------------------------
; Namespace acceptance: raw gates and output for the client programs (test
; artifact, tests/ns/ns.c, tests/ns/nschild.c and tests/ns/drv.c).
;
; ns_call issues one channel call through RST 20h exactly as the register
; ABI states it (kernel/ipc/ipc_call.asm), so the programs exercise the
; page-zero vector exec installed and nothing of the SDK.  ns_syscall
; issues one RST 30h request for a selector the SDK has no wrapper for and
; returns a carried refusal as -errno.  ns_putc writes SIO B's data port
; directly: the console driver is not reachable by channel call in this
; image, and the replay reads the transmitted bytes.
; -----------------------------------------------------------------------------

	.module nscall

	.globl _ns_call
	.globl _ns_syscall
	.globl _ns_putc
	.globl _ns_after_ix, _ns_after_iy, _ns_after_carry

	.area _CODE

; ----------------------------------------------------------------------
; Routine: _ns_call
; Purpose:
;   int ns_call(unsigned char handle, struct ns_msg *msg): one RST 20h
;   channel call with msg's op, DE, HL, buffer (IX) and buffer word (IY).
; Entry:
;   A = handle, DE = msg (sdcccall(1)).  msg: op, pad, de, hl, buffer,
;   word, reply_de, reply_bc (little-endian words).
; Exit:
;   DE = the provider's HL, with its DE and BC stored in reply_de and
;   reply_bc; or DE = -errno for a refusal (reply words unchanged).
;   ns_after_ix and ns_after_iy hold IX and IY as RST 20h returned them
;   (the ABI keeps both: the buffer and its word); ns_after_carry is 1 for
;   a carried (structural) refusal, else 0.
; Clobbers:
;   AF, BC, HL.  IX and IY preserved.
; ----------------------------------------------------------------------
_ns_call::
	push	ix
	push	iy
	push	de			; msg, for the reply
	ex	de,hl
	ld	b,(hl)			; B = op
	inc	hl
	inc	hl
	ld	e,(hl)
	inc	hl
	ld	d,(hl)
	inc	hl
	push	de			; DE argument
	ld	e,(hl)
	inc	hl
	ld	d,(hl)
	inc	hl
	push	de			; HL argument
	ld	e,(hl)
	inc	hl
	ld	d,(hl)
	inc	hl
	push	de			; buffer
	ld	e,(hl)
	inc	hl
	ld	d,(hl)
	push	de
	pop	iy			; IY = buffer word
	pop	ix			; IX = buffer
	pop	hl
	pop	de
	rst	0x20
	ld	(_ns_after_ix),ix	; flags kept: carry is the refusal
	ld	(_ns_after_iy),iy
	pop	ix			; IX = msg
	jr	c,100$
	xor	a
	ld	(_ns_after_carry),a
	ld	10(ix),e
	ld	11(ix),d
	ld	12(ix),c
	ld	13(ix),b
	ex	de,hl
	jr	101$
100$:
	ld	e,a
	ld	a,#1
	ld	(_ns_after_carry),a	; a structural refusal
	ld	a,e
	neg
	ld	e,a
	ld	d,#0xFF
101$:
	pop	iy
	pop	ix
	ret

; ----------------------------------------------------------------------
; Routine: _ns_syscall
; Purpose:
;   int ns_syscall(unsigned char number, void *block): one RST 30h request.
; Entry:
;   A = selector, DE = argument block.
; Exit:
;   DE = the result, or -errno when the gate refused with carry.
; Clobbers:
;   AF, HL.
; ----------------------------------------------------------------------
_ns_syscall::
	ex	de,hl
	rst	0x30
	jr	c,102$
	ex	de,hl
	ret
102$:
	neg
	ld	e,a
	ld	d,#0xFF
	ret

; ----------------------------------------------------------------------
; Routine: _ns_putc
; Purpose:
;   void ns_putc(char c): transmit one byte on SIO B.
; Entry:
;   A = byte.
; Clobbers:
;   Nothing.
; ----------------------------------------------------------------------
_ns_putc::
	out	(0x22),a
	ret

	.area _DATA

_ns_after_ix::	.ds	2
_ns_after_iy::	.ds	2
_ns_after_carry::	.ds	1
