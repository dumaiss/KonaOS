/* KonaOS per-process zone state on the Zephyr-80 Mk2 board (architecture
 * 2.7.6); see kernel/memory/mk2/view.h.  Single-tasking: the nucleus calls
 * this from the loader and the process lifecycle, never from an
 * interrupt.
 */

#include "kernel/memory/mk2/view.h"
#include "kernel/memory/mk2/pages.h"
#include "kernel/event/event.h"

struct kos_zone_state kos_zone_state[PROCESS_TABLE_SIZE];

#if defined(__SDCC)
_Static_assert(sizeof(struct kos_zone_state) == 2u * KOS_ZONES_MAX,
	       "a zone row is the plan and the open-view tops");
_Static_assert(sizeof(kos_zone_state) == 8u * PROCESS_TABLE_SIZE,
	       "one zone row per pid");
_Static_assert(sizeof(struct kos_view) == 13u, "far.asm KOS_VIEW_SIZE");
_Static_assert(__builtin_offsetof(struct kos_view, below) == 3u &&
	       __builtin_offsetof(struct kos_view, entry) == 5u &&
	       __builtin_offsetof(struct kos_view, pages) == 7u,
	       "far.asm KOS_VIEW_BELOW, _ENTRY, _PAGES");
_Static_assert(KOS_VIEW_MAX * 8u <= 0x80u, "a view id is one byte");
#endif

static const uint8_t no_zones[KOS_ZONES_MAX];

void kos_zone_plan_set(uint8_t pid, const uint8_t *zones)
{
	struct kos_zone_state *row = &kos_zone_state[pid];
	uint8_t i;

	if (zones == (const uint8_t *)0) {
		zones = no_zones;
	}
	for (i = 0u; i < KOS_ZONES_MAX; ++i) {
		row->plan[i] = zones[i];
		row->top[i] = 0u;
	}
}

void kos_view_home(void)
{
	uint8_t *top;

	kos_dat_home = (uint8_t *)0;
	if (process_running_pid >= PROCESS_TABLE_SIZE) {
		return;
	}
	top = kos_zone_state[process_running_pid].top;
	kos_view_tops = top;
	kos_view_handler = &kos_event_in_handler[process_running_pid];
	if ((top[0] | top[1] | top[2] | top[3]) == 0u) {
		kos_dat_home = kos_dat_running;
	}
}
