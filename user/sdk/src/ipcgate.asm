; ipcgate.asm: the SDK's channel-call adapter (kos_call).

	.module kos_ipcgate

	.globl _kos_call

	.area _CODE

; ----------------------------------------------------------------------
; Routine: _kos_call
; Purpose:
;   int kos_call(unsigned char handle, struct kos_msg *msg): one channel
;   call (RST 20h, abi/kos/ipc.h) built from msg, with the provider's reply
;   words stored back into msg.  The C side of the register ABI: SDCC's
;   arguments in, the call's registers out, the reply's registers back.
; Entry:
;   A = channel handle, DE = msg (sdcccall(1)).  msg (user/sdk/include/
;   kos/ipc.h): +0 op, +1 refused (out), +2 DE, +4 HL, +6 buffer, +8 buffer
;   word, +10 reply DE (out), +12 reply BC (out).
; Exit:
;   Replied (RST 20h carry clear): DE = the provider's HL (signed result),
;   msg refused = 0, reply DE/BC = the provider's DE and BC.
;   Refused (carry set): DE = -errno from A, msg refused = 1, reply words
;   unchanged.
; Clobbers:
;   AF, BC, HL.  IX and IY are preserved for the C caller (SDCC keeps its
;   frame in IX; IY is saved because SDCC code may hold it across a call
;   site the register ABI does not see).
; Stack:
;   Caller stack: up to 14 bytes during register setup. Six bytes of
;   saves remain when RST pushes its return address. The gate switches
;   stacks itself and returns on this one.
; Mapping:
;   msg and the buffer must lie in the caller's mapping (the buffer inside
;   0100h..DFFFh, which the nucleus checks); no DAT write here.
; Interrupts:
;   No DI/EI here; the gate keeps the caller's IFF.
; Invariants:
;   The message is read before RST 20h and the reply written after it, so
;   msg may live on the caller's stack.  No SDK state is shared between
;   calls.
; ----------------------------------------------------------------------
_kos_call::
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
	rst	0x20			; A = handle
	pop	ix			; IX = msg (flags kept: carry = refusal)
	jr	c,001$
	ld	1(ix),#0
	ld	10(ix),e
	ld	11(ix),d
	ld	12(ix),c
	ld	13(ix),b
	ex	de,hl			; DE = the provider's result
	pop	iy
	pop	ix
	ret
001$:
	ld	1(ix),#1		; a structural refusal: A = errno
	neg
	ld	e,a
	ld	d,#0xFF
	pop	iy
	pop	ix
	ret
