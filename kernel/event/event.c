/* KonaOS device events: the post path (kernel/event, fixed core).
 *
 * `event_post` is the one entry a resident driver's own code calls from its
 * interrupt handler (drivers/include/driver.h): it credits the posted event
 * to a subscription.  It runs in fixed-core code because the driver
 * interrupt that calls it runs with the driver's window mapped, where the
 * movable service CODE and DATA are not
 * visible; everything it touches is permanent common memory.
 *
 * Running subscribers and eligible SDK input sleepers earn pending posts.
 * Other owners accumulate misses. Both counters saturate at FFFFh.
 */

#include "kos/types.h"

#include "kernel/event/event.h"

extern volatile uint8_t process_due;
/** Fixed so the posting driver may hide the process page. */
volatile uint8_t kos_event_sleeping[KOS_EVENT_MAX], kos_event_wake;

/**
 * Fixed-core post path uses only fixed and common subscription state. Invalid ids and
 * free rows return silently; matching encoded owner increments pending
 * with saturation and sets the scan hint, otherwise missed saturates. No
 * locking here: callers serialize posts against row teardown, normally in the
 * nonnested IRQ path.
 */
void kos_event_post(uint16_t sub, uint8_t bank)
{
	struct kos_event_row *row;

	if (sub == 0u || sub > KOS_EVENT_MAX) {
		return;
	}
	row = &kos_event_table[sub - 1u];
	if (row->owner == 0u) {
		return; /* unsubscribed since the driver last heard */
	}
	if (row->owner == bank || row->owner == kos_event_sleeping[sub - 1u]) {
		if (row->owner != bank) {
			kos_event_wake = 1;
			process_due = 1;
		}
		if (row->pending != 0xFFFFu) {
			++row->pending;
		}
		kos_event_maybe = 1u;
	} else if (row->missed != 0xFFFFu) {
		++row->missed;
	}
}
