/* Test-only shell adapter: wraps unmodified user/shell/main.c so test-only
 * publication commands run inside the real shell without modifying shipping
 * user/shell sources.
 *
 * Client safety (APP F-02):
 * - Tracks owned, mapped and published states independently.
 * - Invalidates sd.record before any teardown stage.
 * - Advances each state only after its kernel call returns 0.
 * - Resumes at the first incomplete stage without repeating completed ones.
 */
#include "kos.h"
#include "shell.h"
#include "record.h"

struct sd_publisher {
	int source;
	struct kview view;
	volatile struct sd_record *record;
	unsigned int serial;
	unsigned char owned;
	unsigned char mapped;
	unsigned char published;
	unsigned char inj_fail;
	unsigned char withdraw_calls;
	unsigned char vclose_calls;
	unsigned char xfree_calls;
};

static struct sd_publisher sd;

void shell_banner(void)
{
	console_puts("shmshell ready\r\n");
}

static int sd_end(void)
{
	int rc;

	/* Invalidate pointer access unconditionally before any teardown. */
	sd.record = (volatile struct sd_record *)0;

	if (sd.published != 0u) {
		MARK(p_withdraw);
		++sd.withdraw_calls;
		if ((sd.inj_fail & 1u) != 0u) {
			sd.inj_fail = (unsigned char)(sd.inj_fail & ~1u);
			rc = -KOS_EIO;
		} else {
			rc = xwithdraw(SD_KEY, (unsigned int)sd.source);
		}
		if (rc != 0) {
			return 1;
		}
		sd.published = 0u;
	}
	if (sd.mapped != 0u) {
		MARK(p_close);
		++sd.vclose_calls;
		if ((sd.inj_fail & 2u) != 0u) {
			sd.inj_fail = (unsigned char)(sd.inj_fail & ~2u);
			rc = -KOS_EBUSY;
		} else {
			rc = vclose(&sd.view);
		}
		if (rc != 0) {
			return 1;
		}
		sd.mapped = 0u;
	}
	if (sd.owned != 0u) {
		MARK(p_free);
		++sd.xfree_calls;
		if ((sd.inj_fail & 4u) != 0u) {
			sd.inj_fail = (unsigned char)(sd.inj_fail & ~4u);
			rc = -KOS_EBUSY;
		} else {
			rc = xfree((unsigned int)sd.source);
		}
		if (rc != 0) {
			return 1;
		}
		sd.source = 0;
		sd.owned = 0u;
	}
	MARK(p_clean);
	return 0;
}

static int sd_begin(void)
{
	volatile unsigned char *bytes;
	unsigned int i;

	/* Refuse a second source while any prior state remains live. */
	if (sd.owned != 0u || sd.mapped != 0u || sd.published != 0u) {
		return 1;
	}
	sd.withdraw_calls = 0u;
	sd.vclose_calls = 0u;
	sd.xfree_calls = 0u;
	MARK(p_alloc);
	sd.source = xalloc(SD_PAGE, 0u);
	if (sd.source <= 0) {
		sd.source = 0;
		return 1;
	}
	sd.owned = 1u;
	MARK(p_prepare);
	if (xview((unsigned int)sd.source, 0ul, SD_PAGE, ZONE_SLOT, &sd.view) != 0 ||
	    sd.view.ptr != (void *)ZONE_SLOT_BASE || sd.view.length != SD_PAGE) {
		(void)sd_end();
		return 1;
	}
	MARK(p_map);
	if (vopen(&sd.view) != 0) {
		(void)sd_end();
		return 1;
	}
	sd.mapped = 1u;
	sd.record = (volatile struct sd_record *)sd.view.ptr;
	bytes = (volatile unsigned char *)sd.view.ptr;
	/* Initialize every accessible byte before discovery. */
	MARK(p_fill);
	for (i = 0u; i < SD_PAGE; ++i) {
		bytes[i] = 0u;
	}
	MARK(p_header);
	sd.record->magic = SD_MAGIC;
	sd.record->version = SD_VERSION;
	sd.record->length = (unsigned char)sizeof(struct sd_record);
	sd.record->sequence = ++sd.serial;
	sd.record->mode = SD_MODE_NORMAL;
	sd.record->ready = 1u;
	MARK(p_publish);
	if (xpublish(SD_KEY, (unsigned int)sd.source) != 0) {
		(void)sd_end();
		return 1;
	}
	sd.published = 1u;
	MARK(p_live);
	return 0;
}

static int sd_execute(int argc, char **argv)
{
	int status;
	unsigned char ok;

	if (sd.record == (volatile struct sd_record *)0 ||
	    sd.mapped == 0u || sd.published == 0u || sd.owned == 0u) {
		return shell_run_command(argc, argv);
	}
	MARK(p_arm);
	sd.record->ready = 0u;
	sd.record->complete = 0u;
	sd.record->sequence = ++sd.serial;
	sd.record->ready = 1u;
	MARK(p_launch);
	status = shell_run_command(argc, argv);
	MARK(p_verify);
	ok = (unsigned char)(
		sd.record != (volatile struct sd_record *)0 &&
		sd.view.ptr == (void *)sd.record &&
		sd.record->magic == SD_MAGIC &&
		sd.record->version == SD_VERSION &&
		sd.record->length == (unsigned char)sizeof(struct sd_record) &&
		sd.record->ready == 1u &&
		sd.record->sequence == sd.serial &&
		sd.record->complete == 1u &&
		sd.record->echo == sd.serial &&
		sd.record->size == 16384ul &&
		sd.record->first == 0xE000u &&
		sd.record->second == 0x6000u &&
		status == 0);
	MARK(p_checked);
	if (ok != 0u) {
		MARK(p_accept);
	} else {
		MARK(p_reject);
	}
	return status;
}

static int sd_dispatch(int argc, char **argv)
{
	if (strcmp(argv[0], "sdstart") == 0) {
		return sd_begin();
	}
	if (strcmp(argv[0], "sdstop") == 0) {
		return sd_end();
	}
	if (strcmp(argv[0], "sdprobe") == 0) {
		printf("sd: owned=%u mapped=%u pub=%u ptr=%u w=%u c=%u f=%u\r\n",
		       (unsigned int)sd.owned, (unsigned int)sd.mapped,
		       (unsigned int)sd.published,
		       sd.record != (volatile struct sd_record *)0 ? 1u : 0u,
		       (unsigned int)sd.withdraw_calls,
		       (unsigned int)sd.vclose_calls,
		       (unsigned int)sd.xfree_calls);
		return 0;
	}
	if (strcmp(argv[0], "sdinj") == 0 && argc >= 2) {
		sd.inj_fail = (unsigned char)(argv[1][0] - '0');
		return 0;
	}
	if (sd.record != (volatile struct sd_record *)0 &&
	    sd.mapped != 0u && sd.published != 0u && sd.owned != 0u) {
		if (strcmp(argv[0], "sdbad") == 0) {
			sd.record->version = 2u;
			return 0;
		}
		if (strcmp(argv[0], "sdleak") == 0) {
			sd.record->mode = SD_MODE_LEAK;
			return 0;
		}
		if (strcmp(argv[0], "sdpartial") == 0) {
			sd.record->mode = SD_MODE_PARTIAL;
			return 0;
		}
		if (strcmp(argv[0], "sdinjc") == 0) {
			sd.record->mode = SD_MODE_INJ_CLOSE;
			return 0;
		}
		if (strcmp(argv[0], "sdinjf") == 0) {
			sd.record->mode = SD_MODE_INJ_FREE;
			return 0;
		}
		if (strcmp(argv[0], "sdreset") == 0) {
			sd.record->version = SD_VERSION;
			sd.record->mode = SD_MODE_NORMAL;
			return 0;
		}
		if (strcmp(argv[0], "/fs/sdbench.exe") == 0) {
			return sd_execute(argc, argv);
		}
	}
	return shell_run_command(argc, argv);
}

#define shell_run_command sd_dispatch
#include "main.c"
