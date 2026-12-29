/** Input waits share WAIT's notification race check and low-window scratch. */
#include "kos.h"

/** Hardware and driver buffers are level predicates. A key arriving before
 * WATCH still survives until the locked recheck or a competing read. */
int kos_input_wait(uint8_t keyboard, uint8_t pointer)
{
	struct kos_pid token;
	int rc = kos_process_event(KOS_WAIT_WATCH_KEYS, &token);
	if (rc < 0) return rc;
	token.slot = keyboard;
	return kos_process_event(pointer ? KOS_WAIT_POINTER : KOS_WAIT_KEYS, &token);
}

/** The standard route belongs to the current process. */
void idle_input(void)
{
	(void)kos_input_wait(0, 0);
}

/** Readiness sampling is independent of prior keyboard traffic. */
void idle_input_ready(void)
{
}
