/* Startup-only population of the common event registry. */
#include "kernel/event/event.h"

/**
 * Clear the four common mailboxes, running owner, active frame and scan
 * hint before the first driver can post. These common bytes are outside
 * CRT zeroing. Private bindings were cleared with the process page.
 */
void kos_event_init(void)
{
	uint8_t i;

	for (i = 0u; i < KOS_EVENT_MAX; ++i) {
		struct kos_event_row *row = &kos_event_table[i];

		row->owner = 0u;
		row->handle = 0u;
		row->pending = row->missed = 0u;
	}
	kos_event_owner = kos_event_in_handler = kos_event_maybe = 0u;
	kos_event_frame = kos_event_frame_context = 0u;
}
