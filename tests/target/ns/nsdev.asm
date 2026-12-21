; -----------------------------------------------------------------------------
; KonaOS namespace acceptance: the `nsdev` synthetic publisher (test
; artifact).
;
; One driver-domain channel-call provider whose two publications give the
; DEVICE table a second and third protocol type and a second grouping
; container (tests/target/include/ns_test.h).  The dispatcher enters
; _nsdev_dispatch with the register message of kernel/ipc/ipc_call.asm:
;
;   A = caller identity (pid, or 80h for the nucleus), B = operation,
;   C = the channel's object, DE/HL = arguments, IY = buffer word,
;   IX = request token; the driver CODE pair at windows 3-4 and the
;   driver-state page (these counters) at window 5.
;
; It returns HL, DE and BC with carry clear.  The counters let the client
; read back, through NS_OP_STATE and NS_OP_EVENTS, what the nucleus sent on
; its behalf: ACQUIRE for an exclusive bind, RELEASE when an exclusive
; channel or the last channel naming an object goes, SUBSCRIBE for NOTIFY
; and its unsubscribe (DE = 0) when a subscribed channel is released.
; Like a timer, each object takes one subscriber: a second SUBSCRIBE while
; one is held is EBUSY, until an unsubscribe clears it.
; -----------------------------------------------------------------------------

	.module nsdev

	.globl _nsdev_dispatch
	.globl _nsdev_init
	.globl _nsdev_c_self

NS_OP_PING      = 0
NS_OP_WHOAMI    = 1
NS_OP_STATE     = 2
NS_OP_EVENTS    = 3
OP_SUBSCRIBE    = 0xFD
OP_ACQUIRE      = 0xFE
OP_RELEASE      = 0xFF
NS_MAGIC        = 0x4E53
EINVAL          = 2			; KOS_EINVAL (abi/kos/errno.h)
EBUSY           = 4			; KOS_EBUSY

	.area _DRIVER_SMALL

; ----------------------------------------------------------------------
; Routine: _nsdev_dispatch
; Purpose:
;   Answer one channel call deterministically and count lifecycle
;   operations.
; Entry:
;   The provider register message above; driver stack.
; Exit:
;   HL = result, DE and BC = reply words; carry clear.
; Clobbers:
;   AF, BC, DE, HL.  IX and IY preserved.
; Stack / Mapping / Interrupts:
;   None beyond the return; no DAT write; IFF unchanged.
; ----------------------------------------------------------------------
_nsdev_dispatch::
	ld	hl,(nsdev_calls)
	inc	hl
	ld	(nsdev_calls),hl
	ld	l,a			; L = caller identity
	ld	a,b
	cp	#NS_OP_PING
	jr	z,100$
	cp	#NS_OP_WHOAMI
	jr	z,101$
	cp	#NS_OP_STATE
	jr	z,102$
	cp	#NS_OP_EVENTS
	jr	z,108$
	cp	#OP_SUBSCRIBE
	jr	z,103$
	cp	#OP_ACQUIRE
	jr	z,104$
	cp	#OP_RELEASE
	jr	z,105$
	ld	hl,#-EINVAL
	or	a
	ret
100$:					; PING: DE stays the caller's DE
	ld	hl,#NS_MAGIC
	or	a
	ret
101$:					; WHOAMI: DE = object << 8 | caller
	ld	d,c
	ld	e,l
	ld	hl,#NS_MAGIC
	or	a
	ret
102$:					; STATE
	ld	a,(nsdev_acquires)
	ld	e,a
	ld	a,(nsdev_releases)
	ld	d,a
	ld	a,(nsdev_last)
	ld	c,a
	ld	a,(nsdev_subscribes)
	ld	b,a
	ld	hl,(nsdev_calls)
	or	a
	ret
103$:					; SUBSCRIBE: C = object, DE = subscription
	ld	a,c
	and	#1			; objects 1 and 0: one holder byte each
	ld	hl,#nsdev_holder
	add	a,l
	ld	l,a
	ld	a,h
	adc	a,#0
	ld	h,a
	ld	a,d
	or	e
	jr	z,109$
	ld	a,(hl)
	or	a
	jr	nz,110$			; held: the second subscriber is refused
	ld	(hl),e
	ld	a,c
	ld	(nsdev_last),a
	ld	hl,#nsdev_subscribes
	jr	106$
109$:					; DE = 0: unsubscribe
	ld	(hl),a
	ld	hl,#nsdev_unsubscribes
	jr	106$
110$:
	ld	hl,#-EBUSY
	or	a
	ret
104$:
	ld	hl,#nsdev_acquires
	jr	106$
105$:
	ld	hl,#nsdev_releases
106$:
	inc	(hl)
	ld	hl,#0
	or	a
	ret
108$:					; EVENTS
	ld	a,(nsdev_holder)
	ld	e,a
	ld	a,(nsdev_holder + 1)
	ld	d,a
	ld	a,(nsdev_unsubscribes)
	ld	l,a
	ld	h,#0
	or	a
	ret

; ----------------------------------------------------------------------
; Routine: _nsdev_init
; Purpose:
;   Driver activation: keep the C endpoint's own number (the image's one
;   dependency, boot->deps[0], for NS_C_OP_NEST) and clear the counters.
;   uint8_t nsdev_init(const struct driver_boot *boot) under sdcccall(1).
; Entry:
;   HL = boot record {api, deps}; driver state mapped.
; Exit:
;   A = 0 (ready).
; Clobbers:
;   AF, B, HL.
; Stack / Mapping / Interrupts:
;   None; no DAT write; IFF unchanged.
; ----------------------------------------------------------------------
_nsdev_init::
	inc	hl
	inc	hl
	ld	a,(hl)
	inc	hl
	ld	h,(hl)
	ld	l,a			; HL = boot->deps
	ld	a,(hl)
	ld	(_nsdev_c_self),a
	ld	hl,#nsdev_calls
	ld	b,#nsdev_end - nsdev_calls
	xor	a
107$:
	ld	(hl),a
	inc	hl
	djnz	107$
	ret

	.area _DRIVER_STATE

nsdev_calls:		.ds	2	; requests served
nsdev_acquires:		.ds	1
nsdev_releases:		.ds	1
nsdev_subscribes:	.ds	1
nsdev_last:		.ds	1	; object of the last SUBSCRIBE
nsdev_unsubscribes:	.ds	1
nsdev_holder:		.ds	2	; subscription held: object 0, object 1
nsdev_end:
