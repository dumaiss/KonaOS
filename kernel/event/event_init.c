/* Startup-only population of the common event registry. */
#include "kernel/event/event.h"

/**
 * Initialize every subscription field and per-process flag/frame before
 * drivers post. This loader-group initialization explicitly clears common data
 * omitted from CRT zeroing. It does not assign kos_event_maybe: an initial
 * scan can clear a spurious hint, and zero owners prevent delivery.
 */
void kos_event_init(void)
{
	uint8_t i;

	for (i = 0u; i < KOS_EVENT_MAX; ++i) {
		struct kos_event_row *row = &kos_event_table[i];

		row->owner = 0u;
		row->bank = 0u;
		row->pending = 0u;
		row->missed = 0u;
		row->trampoline = 0u;
		row->handler = 0u;
		row->handle = 0u;
		row->reserved = 0u;
	}
	for (i = 0u; i < KOS_EVENT_IN_HANDLER_SIZE; ++i) {
		kos_event_in_handler[i] = 0u;
		kos_event_frame_context[i] = 0u;
		kos_event_frame[i] = 0u;
	}
}
