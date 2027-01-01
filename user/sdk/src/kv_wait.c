/** Events for a program's main loop. */
#include "kv_internal.h"

int kv_event(struct kv_packet *event)
{
	int rc;

	if (!kv.kept) {
		if (!kv.on) return -KOS_ENODEV;
		rc = kv_drain(0, (struct kv_packet *)0);
		if (rc < 0) return rc;
		if (!kv.kept) return 0;
	}
	*event = kv.event[kv.first];
	kv.first = (kv.first + 1u) & (KV_KEPT - 1u);
	--kv.kept;
	if (event->op == KV_KEY) kv.keys += event->data.b[3];
	return 1;
}

int kv_wait(uint8_t mask, uint16_t ticks)
{
	uint8_t kept;
	int why;

	if (!kv.on) return -KOS_ENODEV;
	if (kv.kept || (kv.reasons & mask)) ticks = KOS_POLL;
	/* The death of an unrelated program and the registration bit mean
	 * nothing to a caller that did not ask for them. */
	do {
		why = kv_sleep(mask, ticks);
		if (why < 0) return why;
		kept = (kv.reasons | (uint8_t)why) & (mask | KV_MAIL | KOS_EV_TIMEOUT);
		if (kv.kept) kept |= KV_MAIL;
	} while (!kept && ticks == KOS_FOREVER);
	kv.reasons &= ~kept;
	return kept;
}
