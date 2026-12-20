/* Test-only SDBench adapter: wraps unmodified UserSoftware/SDBench/sdbench.c
 * so result delivery runs strictly after file close and outside all benchmark
 * intervals, without modifying shipping SDBench sources.
 *
 * Client safety (APP F-02):
 * - Tracks alias_owned and view_mapped independently.
 * - Invalidates pointer access before vclose.
 * - Never calls xfree while view_mapped is still set, and never repeats a
 *   completed vclose on retry.
 */
#define main sdbench_orig_main
#include "sdbench.c"
#undef main

#include "record.h"

struct sd_consumer {
	int alias;
	struct kview view;
	volatile struct sd_record *record;
	unsigned char owned;
	unsigned char mapped;
	unsigned char inj_fail;
	unsigned char vclose_calls;
	unsigned char xfree_calls;
};

static struct sd_consumer sdc;

static int sd_consumer_teardown(void)
{
	int rc;

	/* Invalidate pointer access unconditionally before teardown. */
	sdc.record = (volatile struct sd_record *)0;

	if (sdc.mapped != 0u) {
		MARK(c_close);
		++sdc.vclose_calls;
		if ((sdc.inj_fail & 1u) != 0u) {
			sdc.inj_fail = (unsigned char)(sdc.inj_fail & ~1u);
			rc = -KOS_EBUSY;
		} else {
			rc = vclose(&sdc.view);
		}
		if (rc != 0) {
			return 1;
		}
		sdc.mapped = 0u;
	}
	if (sdc.owned != 0u) {
		MARK(c_detach);
		++sdc.xfree_calls;
		if ((sdc.inj_fail & 2u) != 0u) {
			sdc.inj_fail = (unsigned char)(sdc.inj_fail & ~2u);
			rc = -KOS_EBUSY;
		} else {
			rc = xfree((unsigned int)sdc.alias);
		}
		if (rc != 0) {
			return 1;
		}
		sdc.alias = 0;
		sdc.owned = 0u;
	}
	MARK(c_end);
	return 0;
}

static void sd_deliver(uint32_t size, const struct digest *verified)
{
	unsigned char mode = SD_MODE_NORMAL;

	sdc.alias = 0;
	sdc.record = (volatile struct sd_record *)0;
	sdc.owned = 0u;
	sdc.mapped = 0u;
	sdc.inj_fail = 0u;
	sdc.vclose_calls = 0u;
	sdc.xfree_calls = 0u;

	MARK(c_lookup);
	sdc.alias = xopen(SD_KEY);
	if (sdc.alias <= 0) {
		sdc.alias = 0;
		MARK(c_absent);
		return;
	}
	sdc.owned = 1u;
	MARK(c_prepare);
	if (xview((unsigned int)sdc.alias, 0ul, SD_PAGE, ZONE_SLOT, &sdc.view) != 0 ||
	    sdc.view.ptr != (void *)ZONE_SLOT_BASE || sdc.view.length != SD_PAGE) {
		(void)sd_consumer_teardown();
		return;
	}
	MARK(c_map);
	if (vopen(&sdc.view) != 0) {
		(void)sd_consumer_teardown();
		return;
	}
	sdc.mapped = 1u;
	sdc.record = (volatile struct sd_record *)sdc.view.ptr;
	MARK(c_native);
	if (sdc.record->magic == SD_MAGIC &&
	    sdc.record->version == SD_VERSION &&
	    sdc.record->length == (unsigned char)sizeof(struct sd_record) &&
	    sdc.record->ready == 1u &&
	    sdc.record->sequence != 0u &&
	    sdc.record->complete == 0u) {
		mode = sdc.record->mode;
		sdc.record->echo = sdc.record->sequence;
		((volatile unsigned char *)&sdc.record->size)[0] = (unsigned char)size;
		((volatile unsigned char *)&sdc.record->size)[1] = (unsigned char)(size >> 8);
		((volatile unsigned char *)&sdc.record->size)[2] = (unsigned char)(size >> 16);
		((volatile unsigned char *)&sdc.record->size)[3] = (unsigned char)(size >> 24);
		sdc.record->first = verified->first;
		sdc.record->second = verified->second;
		if (mode == SD_MODE_PARTIAL) {
			/* Controlled test-only exit after body fields changed,
			 * before committing complete=1. */
			MARK(c_partial);
			exit(9);
		}
		sdc.record->complete = 1u;
	}
	MARK(c_done);
	if (mode == SD_MODE_LEAK) {
		MARK(c_leak);
		return;
	}
	if (mode == SD_MODE_INJ_CLOSE) {
		sdc.inj_fail = 1u;
		if (sd_consumer_teardown() != 0) {
			/* First teardown stopped at vclose; pointer is NULL,
			 * mapped=1, owned=1, xfree not called yet. */
			if (sdc.record != (volatile struct sd_record *)0 ||
			    sdc.mapped != 1u || sdc.owned != 1u ||
			    sdc.vclose_calls != 1u || sdc.xfree_calls != 0u) {
				exit(11);
			}
		}
	} else if (mode == SD_MODE_INJ_FREE) {
		sdc.inj_fail = 2u;
		if (sd_consumer_teardown() != 0) {
			/* First teardown completed vclose, stopped at xfree;
			 * pointer is NULL, mapped=0, owned=1. */
			if (sdc.record != (volatile struct sd_record *)0 ||
			    sdc.mapped != 0u || sdc.owned != 1u ||
			    sdc.vclose_calls != 1u || sdc.xfree_calls != 1u) {
				exit(12);
			}
		}
	}
	if (sd_consumer_teardown() != 0) {
		exit(13);
	}
	if (mode == SD_MODE_INJ_CLOSE &&
	    (sdc.vclose_calls != 2u || sdc.xfree_calls != 1u)) {
		exit(14);
	}
	if (mode == SD_MODE_INJ_FREE &&
	    (sdc.vclose_calls != 1u || sdc.xfree_calls != 2u)) {
		exit(15);
	}
}

int main(int argc, char **argv)
{
	int rc = sdbench_orig_main(argc, argv);

	if (rc == 0 && shared_mode == 0u && rows[0].bytes != 0ul) {
		sd_deliver(rows[0].bytes, &rows[0].digest);
	}
	return rc;
}
