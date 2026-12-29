/* Driver-owned status leaves for a completed kernel crossing. Included
 * only in fixed code. These operations borrow driver DATA5 under DI.
 * No selected register or active driver frame may cross this boundary. */
#ifndef KOS_INPUT_READY_H
#define KOS_INPUT_READY_H
#include "drivers/hid/hid_driver.h"
#include "hardware.h"
#include "ioc_protocol.h"
#include "kos/protocol.h"

_Static_assert(KOS_SIO0B_CTRL == 0x23 && KOS_SIO1B_CTRL == 0x33 &&
	       KOS_SIO_RR0_RX_AVAILABLE == 1 && KOS_IOC_WR0_RESET_EXT_STATUS == 16 &&
	       KOS_IOC_HID_DOORBELL_MASK == 32 && IOC_HID_SERVICE_LEVEL == 77 &&
	       IOC_HID_KEYS == 1 && IOC_HID_POINTER == 2 &&
	       KSIO_RESCUE_OWNER == 4 && KSIO_RESCUE_HELD == 16, "input wires");
_Static_assert(INPUT_SERIAL == 2 && INPUT_HID == 4 && INPUT_CONSOLE == 8 &&
	       INPUT_OWNER == 16 && INPUT_SHORT == 32 && INPUT_MOUSE == 128,
	       "input route flags");
_Static_assert(__builtin_offsetof(struct khid_state, ioc_handle) == 0 &&
	       __builtin_offsetof(struct khid_state, count) == 3 &&
	       __builtin_offsetof(struct khid_state, penalty) == 4 &&
	       __builtin_offsetof(struct khid_state, backoff) == 5 &&
	       __builtin_offsetof(struct khid_state, mouse_penalty) == 6 &&
	       __builtin_offsetof(struct khid_state, failed) == 51 &&
	       __builtin_offsetof(struct khid_state, level) == 52 &&
	       __builtin_offsetof(struct khid_state, pending) == 53 &&
	       __builtin_offsetof(struct khid_state, uncertain) == 54,
	       "input state offsets");

/** Read each eligible lane once. Keep routes and separate causes in
 * registers on the masked timer path. No data read or provider call.
 * A shared high requests classification only after full detachment.
 * Implementation walkthrough:
 * 1. Resolve the console gesture before sampling the serial lane.
 * 2. Sample only a free lane. A quiet and healthy state needs no writes.
 * 3. Resolve local and muted hints even on busy or absent transport.
 * 4. Report short recovery independently of readiness. */
static uint8_t input_hints(uint8_t routes) __naked
{
	(void)routes;
	__asm
	; Routine: input_hints
	; Entry: A=routes, DI, driver DATA5 mapped.
	; Exit: A=hints. IX, IY, alternates, IFF and mapping unchanged.
	; Clobbers: AF/BC/DE/HL. Stack: two bytes maximum, no calls.
	; Phase 1: B routes, C hints. Never read serial during direct hold.
	ld	b,a
	ld	c,#0
	bit	3,b
	jr	z,00104$
	set	1,b
	ld	hl,(_input_serial_rescue)
	ld	a,h
	or	l
	jr	z,00103$
	bit	2,(hl)
	jr	z,00103$
	set	4,c
	bit	4,(hl)
	jr	z,00105$
	set	3,c
	jr	00105$
00103$:
	set	2,b
	jr	00105$
00104$:
	bit	1,b
	jr	z,00106$
00105$:
	ld	hl,(_input_serial_hold)
	ld	a,h
	or	l
	jr	z,00106$
	ld	a,(hl)
	or	a
	jr	nz,00106$
	in	a,(0x23)
	rrca
	jr	nc,00106$
	set	1,c
00106$:
	ld	a,b
	and	#0x84
	ld	a,c
	ret	z
	; Phase 2: only an available idle lane can supply a fresh level.
	ld	de,(_input_keyboard)
	ld	a,d
	or	e
	jr	nz,00107$
	ld	a,c
	or	#32
	ret
00107$:
	ld	a,(de)
	or	a
	jr	z,00120$
	ld	hl,(_input_ioc_busy)
	ld	a,h
	or	l
	jr	z,00120$
	ld	a,(hl)
	or	a
	jr	nz,00121$
	ld	a,#0x10
	out	(0x33),a
	in	a,(0x33)
	and	#0x20
	jr	nz,00122$
	; With a released line, clear ring count, penalty, backoff,
	; mouse penalty, failed, pending and uncertain need no action.
	ex	de,hl
	inc	hl
	inc	hl
	inc	hl
	or	(hl)
	inc	hl
	or	(hl)
	inc	hl
	or	(hl)
	inc	hl
	or	(hl)
	ld	de,#45
	add	hl,de
	or	(hl)
	inc	hl
	inc	hl
	or	(hl)
	inc	hl
	or	(hl)
	ld	a,c
	ret	z
	xor	a
	jr	00122$
00120$:
	ld	a,#1
	jr	00122$
00121$:
	ld	a,#2
00122$:
	; Phase 3: H low (0), absent (1), busy (2) or high (32).
	; IX state, E pending, D uncertain. Ring bytes survive backoff.
	ld	h,a
	push	ix
	ld	ix,(_input_keyboard)
	ld	e,53(ix)
	ld	d,54(ix)
	bit	2,b
	jr	z,00109$
	ld	a,3(ix)
	or	a
	jr	nz,00108$
	bit	0,e
	jr	z,00109$
	ld	a,4(ix)
	or	a
	jr	nz,00109$
00108$:
	set	2,c
00109$:
	bit	1,e
	jr	z,00110$
	bit	7,b
	jr	z,00110$
	ld	a,d
	or	6(ix)
	jr	nz,00110$
	set	7,c
00110$:
	ld	a,h
	rrca
	jr	c,00118$
	rrca
	jr	c,00117$
	or	a
	jr	nz,00112$
	; A real release resets only an uninhibited keyboard.
	bit	0,e
	jr	nz,00115$
	ld	a,d
	or	a
	jr	nz,00118$
	ld	4(ix),a
	ld	5(ix),a
	jr	00116$
00112$:
	ld	a,4(ix)
	or	a
	jr	nz,00118$
	ld	a,52(ix)
	cp	#77
	jr	c,00114$
	; A failed unclaimed read before the first claim cannot have
	; enabled mouse notification. Only the keyboard can assert.
	ld	a,(_input_mouse_endpoint)
	or	a
	jr	z,00114$
	ld	a,(_input_mouse_owner)
	or	d
	jr	z,00114$
	ld	a,(_input_delay)
	ld	hl,#_input_work
	or	(hl)
	jr	nz,00116$
	inc	(hl)
	jr	00116$
00114$:
	bit	2,b
	jr	z,00116$
	set	2,c
	jr	00116$
	; Phase 4: a selected register gives no evidence about the line.
	; While busy only an actual failure or uncertainty admits repair.
00115$:
	ld	a,4(ix)
	or	a
	jr	nz,00118$
00116$:
	bit	7,b
	jr	z,00117$
	ld	a,6(ix)
	or	a
	jr	nz,00118$
00117$:
	ld	a,d
	or	51(ix)
	jr	z,00119$
00118$:
	set	5,c
00119$:
	ld	a,c
	pop	ix
	ret
	__endasm;
}
#endif
