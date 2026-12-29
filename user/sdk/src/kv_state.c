/** Shared state and cleanup of the desktop connection. */
#include "kv_internal.h"

struct kv_state kv;
struct kv_header kv_desktop;

void kv_drop(void)
{
	kv.on = 0;
	if (kv.page < 0) return;
	(void)vfree(&kv.view);
	(void)xfree((unsigned int)kv.page);
	kv.page = -1;
}

int kv_sleep(uint8_t mask, uint16_t ticks)
{
	int why, rc;

	why = kos_wait_any(0, mask | KV_MAIL | KV_REG | KOS_EV_DEATH, ticks, 0);
	if (why < 0) return why;
	if (why & KOS_EV_DEATH) {
		kv.reasons |= KOS_EV_DEATH;
		if (kos_alive(&kv_desktop.desktop) != 1) {
			kv_drop();
			return -KOS_ESTALE;
		}
	}
	/* The desktop takes a slot back by replacing the answer in the row. */
	if (kv.on && (why & KV_REG)) {
		rc = vopen(&kv.view);
		if (rc) return rc;
		rc = KV_ROW()->answered ? KV_ROW()->result : kv.slot;
		(void)vclose(&kv.view);
		if (rc != kv.slot) {
			kv_drop();
			return -KOS_ESTALE;
		}
	}
	return why;
}
