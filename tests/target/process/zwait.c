/* Headless subscriber. No input channels, console, idle loop or fallback. */
#include "kos.h"
#include "kos/event.h"
#include "kos/timer.h"

static volatile uint8_t fired;

static void on_tick(unsigned count, unsigned missed)
{
	(void)missed;
	if (count) fired = 1;
}

/** Observe before the predicate. Stop the timer before deliberately
 * reusing the stale token to prove a delivered event prevents sleep. */
int main(void)
{
	struct kos_wait_token token;
	int timer = timer_open();
	if (timer < 0 || notify(timer, on_tick) < 0) return 1;
	if (kos_observe_events(&token) < 0 || timer_event(timer, 6400u) < 0)
		return 2;
	if (!fired && kos_wait_events(&token) < 0) return 3;
	if (!fired || timer_event(timer, 0) < 0) return 4;
	if (kos_wait_events(&token) < 0) return 5;
	if (notify(timer, (kos_event_handler_t)0) < 0) return 6;
	if (kos_wait_events(&token) != -KOS_ENOENT) return 7;
	return unbind((uint8_t)timer) < 0 ? 8 : 0;
}
