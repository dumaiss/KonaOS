/** Waiting for the screen. Contracts are in kos/screen_lock.h. */
#include "kos.h"
#include "kos/screen_lock.h"

/** KView can hold the lock as long as a menu is open, and says so in want.
 * Everybody else holds it for some 50 ms at most, so after a second the
 * holder must have ended. The lock then stays taken, now for the caller. */
void kos_screen_take(void)
{
	uint8_t left = 160u;

	while (KOS_SCREEN->place) {
		if (!KOS_SCREEN->want && (kos_screen_try() || !--left)) return;
		(void)kos_wait_any(0u, 0u, 1u, 0u);
	}
}
