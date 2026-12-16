/* KonaOS device events: the post path (kernel/event, fixed core).
 *
 * `event_post` is the one entry a resident driver's own code calls from its
 * interrupt handler (drivers/include/driver.h): it credits the posted event
 * to a subscription.  It runs in fixed-core code because the driver
 * interrupt that calls it runs with the driver's window mapped, where the
 * movable service CODE and DATA are not
 * visible; everything it touches is permanent common memory.
 *
 * The event counts as pending exactly while its subscriber is the process
 * the interrupted context runs for (kernel/event/event_common.asm
 * kos_event_post_context): the owner's own code and the kernel work it asked
 * for keep it pending, a run of any other process - a child it started -
 * drops it into `missed`.  Both counters saturate at FFFFh.
 */

#include "kos/types.h"

#include "kernel/event/event.h"

/**
 * Fixed-core post path uses only common subscription state. Invalid ids and
 * free rows return silently; matching page-zero identity increments pending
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
	if (row->bank == bank) {
		if (row->pending != 0xFFFFu) {
			++row->pending;
		}
		kos_event_maybe = 1u;
	} else if (row->missed != 0xFFFFu) {
		++row->missed;
	}
}
