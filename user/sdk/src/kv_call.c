/** Packets: one command at a time, events kept in order. */
#include "kv_internal.h"

int kv_drain(uint16_t request, struct kv_packet *reply)
{
	volatile struct kv_ring *ring;
	struct kv_packet packet;
	uint8_t at, end, found = 0, want = 0;
	int rc = vopen(&kv.view);

	if (rc) return rc;
	ring = KV_CAME(kv.slot);
	end = ring->write_count;
	/* A count beyond the ring can only come from a broken program. */
	if ((uint8_t)(end - kv.taken) > KV_EVENT_PLACES) {
		(void)vclose(&kv.view);
		return -KOS_EIO;
	}
	for (at = kv.taken; at != end; ++at) {
		memcpy(&packet, (uint8_t *)ring + 16u + ((at & (KV_EVENT_PLACES - 1u)) << 4),
		       sizeof packet);
		if (packet.request) {
			/* An older reply that stayed behind kept events is skipped. */
			if (reply && packet.request == request) {
				*reply = packet;
				found = 1;
			}
		} else if (at == kv.taken) {
			if (kv.kept == KV_KEPT) continue;
			kv.event[(kv.first + kv.kept) & (KV_KEPT - 1u)] = packet;
			++kv.kept;
		} else continue;
		if (at == kv.taken) {
			++kv.taken;
			want = 1;
		}
	}
	if (want) {
		ring->read_count = kv.taken;
		want = ring->want_space;
	}
	(void)vclose(&kv.view);
	if (want) (void)kos_notify(&kv_desktop.desktop, KV_SPACE);
	return found;
}

/**
 * Implementation walkthrough:
 * 1. Empty the ring first. At most seven events can then arrive before the
 *    reply, so the desktop always finds a place for it.
 * 2. Write the packet, then the count, then notify. Only this call sends
 *    and it waits for the reply, so four places can never be full.
 * 3. Sleep until the reply is there. Keep the program's other reasons.
 */
int kv_call(struct kv_packet *packet)
{
	volatile struct kv_ring *ring;
	int rc;

	/* Phase 1. */
	if (!kv.on) return -KOS_ENODEV;
	if (packet->length > KV_DATA_BYTES) return -KOS_EINVAL;
	rc = kv_drain(0, (struct kv_packet *)0);
	if (rc < 0) return rc;
	rc = vopen(&kv.view);
	if (rc) return rc;
	if (KV_CAME(kv.slot)->write_count != kv.taken && kv.kept == KV_KEPT) {
		(void)vclose(&kv.view);
		return -KOS_ENOSPC;
	}
	/* Phase 2. */
	if (!++kv.request) ++kv.request;
	packet->request = kv.request;
	ring = KV_SENT(kv.slot);
	memcpy((uint8_t *)ring + 16u + ((kv.sent & (KV_COMMAND_PLACES - 1u)) << 4), packet,
	       sizeof *packet);
	ring->write_count = ++kv.sent;
	(void)vclose(&kv.view);
	rc = kos_notify(&kv_desktop.desktop, KV_MAIL);
	/* Phase 3. */
	while (rc >= 0) {
		rc = kv_drain(kv.request, packet);
		if (rc) return rc < 0 ? rc : 0;
		rc = kv_sleep(0, KOS_FOREVER);
	}
	if (rc == -KOS_ESTALE && kv.on) kv_drop();
	return rc;
}
