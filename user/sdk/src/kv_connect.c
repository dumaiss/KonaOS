/** Registration: one row for this process slot, answered by the desktop. */
#include "kv_internal.h"

uint8_t kv_ask(uint8_t operation)
{
	volatile struct kv_row *row = KV_ROW();
	uint8_t number = row->request;

	do ++number; while (!number || number == row->answered);
	row->request = 0;
	row->generation = kv.self.generation;
	row->operation = operation;
	row->request = number;
	return number;
}

int kv_answer(uint8_t request)
{
	volatile struct kv_row *row = KV_ROW();
	int result;

	if (row->answered != request || row->answered_generation != kv.self.generation)
		return -KOS_EAGAIN;
	result = row->result;
	return row->answered == request ? result : -KOS_EAGAIN;
}

/** Send one request and sleep until its answer. Return a result byte. */
static int transact(uint8_t operation)
{
	uint8_t number;
	int rc = vopen(&kv.view);

	if (rc) return rc;
	number = kv_ask(operation);
	(void)vclose(&kv.view);
	rc = kos_notify(&kv_desktop.desktop, KV_REG);
	while (!rc) {
		rc = vopen(&kv.view);
		if (rc) break;
		rc = kv_answer(number);
		(void)vclose(&kv.view);
		if (rc != -KOS_EAGAIN) return rc;
		rc = kv_sleep(0, KOS_FOREVER);
		if (rc > 0) rc = 0;
	}
	return rc;
}

/**
 * Implementation walkthrough:
 * 1. Open the page and copy its header. Refuse anything unknown before
 *    writing the first byte.
 * 2. Ask for a slot. ESTALE has given everything back already.
 */
int kv_connect(uint8_t zone)
{
	int rc;

	if (kv.on) return -KOS_EBUSY;
	/* Phase 1. The view stays prepared, so later calls only open it. */
	kv.page = xopen(KV_NAME);
	if (kv.page < 0) return kv.page;
	rc = xview((unsigned int)kv.page, 0, KV_PAGE_BYTES, zone, &kv.view);
	if (rc) {
		(void)xfree((unsigned int)kv.page);
		return rc;
	}
	rc = kos_self(&kv.self);
	if (!rc) rc = xread((unsigned int)kv.page, 0, &kv_desktop, sizeof kv_desktop);
	if (rc > 0) rc = 0;
	if (!rc && (memcmp(kv_desktop.signature, "KV01", 4) || kv_desktop.major != KV_MAJOR ||
		    kv_desktop.minor != KV_MINOR || kv_desktop.slots != KV_CLIENTS))
		rc = -KOS_ENOTSUP;
	if (!rc && kos_alive(&kv_desktop.desktop) != 1) rc = -KOS_ENOENT;
	if (!rc && kv_desktop.away) rc = -KOS_EHELD;
	if (rc) {
		kv_drop();
		return rc;
	}
	/* Phase 2. A fresh slot begins with both counts at zero. */
	kv.sent = kv.taken = kv.reasons = kv.first = kv.kept = kv.keys = 0;
	kv.request = 0;
	rc = transact(KV_CONNECT);
	if (rc >= 0 && rc < (int)KV_CLIENTS) {
		kv.slot = (uint8_t)rc;
		kv.on = 1;
		return 0;
	}
	if (rc == -KOS_ESTALE) {
		/* From the wait the page is gone already, from Notify it is not. */
		rc = -KOS_ENOENT;
	}
	kv_drop();
	return rc < 0 ? rc : rc == (int)KV_FULL ? -KOS_ENOSPC : -KOS_EIO;
}

void kv_disconnect(void)
{
	if (!kv.on) return;
	/* The answer "closed" is expected here and must not look like a loss. */
	kv.on = 0;
	(void)transact(KV_DISCONNECT);
	kv_drop();
}
