; -----------------------------------------------------------------------------
; Register entry of the ROMFS FILE endpoint (kernel/romfs/endpoint.c), in the
; loader CODE group.  The dispatcher enters it as a channel-call handler
; (kernel/ipc/ipc_call.asm); it hands the message to the C body as a
; struct romfs_msg on the driver stack and returns the body's reply.
; -----------------------------------------------------------------------------

	.module romfs_endpoint_entry
	.globl _romfs_endpoint

	.area _LOADER_EXT

; ----------------------------------------------------------------------
; Routine: _romfs_endpoint_entry
; Purpose:
;   Channel-call handler shim for the ROMFS endpoint.
; Entry:
;   A = caller identity, B = op, C = object, DE, HL = arguments, IY =
;   buffer word, IX = request token; loader CODE pair at windows 3-4.
; Exit:
;   HL = signed result, DE and BC = reply words (struct romfs_msg's
;   reply_de and reply_bc, zero unless the operation sets them).
; Clobbers:
;   AF, IX.  IY preserved (the C body may use it).
; Stack:
;   18 bytes (saved IY and the 16-byte message) plus the body's use.
; Mapping / Interrupts:
;   None; unchanged.
; Implementation walkthrough:
;   1. Save IY, then push zero reply words and the message registers so
;      the stack holds struct romfs_msg at SP.
;   2. Call the body with HL = the message.
;   3. Load the reply words, drop the message and restore IY.
; ----------------------------------------------------------------------
_romfs_endpoint_entry::
	; Phase 1: IY, zero reply words, then the message registers.
	push	iy
	push	hl
	ld	hl,#0
	ex	(sp),hl			; reply_bc = 0; HL is the argument again
	push	hl
	ld	hl,#0
	ex	(sp),hl			; reply_de = 0
	push	ix			; token
	push	iy			; buffer word
	push	hl
	push	de
	push	bc			; object (C), op (B)
	push	af			; flags, caller (A)
	; Phase 2: the body.
	ld	hl,#0
	add	hl,sp
	call	_romfs_endpoint
	; Phase 3: reply words, drop the message, IY back.
	ex	de,hl			; HL = result
	ld	iy,#12
	add	iy,sp
	ld	e,0(iy)
	ld	d,1(iy)
	ld	c,2(iy)
	ld	b,3(iy)
	ld	iy,#16
	add	iy,sp
	ld	sp,iy
	pop	iy
	ret
