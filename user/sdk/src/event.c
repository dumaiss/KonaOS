/**
 * event.c: SDK implementation/contracts. Public declarations own
 * caller-facing behavior; definitions document local state and ordering.
 */

#include "kos.h"

#include "kos/event.h"
#include "kos/protocol.h"
#include "kos/syscall.h"

#include "kos_internal.h"

/* The libkos trampoline the nucleus returns to for a delivery.  Its
 * address is only ever passed as the subscription block's `trampoline`; a
 * program never calls it. */
extern void kos_event_entry(unsigned int count, unsigned int missed);

/**
 *  Marshal the truncated8-bit handle, handler address and permanent trampoline
 * through shared scratch.
 * @see user/sdk/include/kos/event.h for caller contract.
 */
int notify(int handle, kos_event_handler_t handler)
{
	kos_scratch.notify.handle = (unsigned char)handle;
	kos_scratch.notify.reserved = 0u;
	kos_scratch.notify.handler = (unsigned int)handler;
	kos_scratch.notify.trampoline = (unsigned int)kos_event_entry;
	return kos_syscall(KOS_SYSCALL_NOTIFY, &kos_scratch.notify);
}

/**
 *  Send TIMER EVENT with period_counts' low word in DE and its high word in
 * HL, no buffer.
 * @see user/sdk/include/kos/event.h for caller contract.
 */
int timer_event(int handle, uint32_t period_counts)
{
	struct kos_msg msg;

	msg.op = KTIMER_OP_EVENT;
	msg.de = (uint16_t)period_counts;
	msg.hl = (uint16_t)(period_counts >> 16);
	msg.word = 0u;
	return kos_call((unsigned char)handle, &msg);
}
