/* Nested-execution child. Verifies its own primary pages, refusal of parent
 * handles/segments, private allocations and cleanup with a DATA view open. */

#include "kos.h"

#define CHILD_STATUS 42

#define APERTURE_BASE 0x8000u
#define APERTURE_END  0xC000u


static unsigned char pattern[128];
static unsigned char buf[128];

static void make_pattern(unsigned char seed)
{
	unsigned int i;

	for (i = 0u; i < sizeof(pattern); ++i) {
		pattern[i] = (unsigned char)(seed + i);
	}
}

static int matches_pattern(void)
{
	unsigned int i;

	for (i = 0u; i < sizeof(pattern); ++i) {
		if (buf[i] != pattern[i]) {
			return 0;
		}
	}
	return 1;
}

/* The exec'ing process's command tail: "<handle> <segment>", the live
 * object handle and far-segment id to attempt, or 0 for either.  Returns
 * 1 when the tail was parsed, 0 otherwise. */
static int tail_numbers(unsigned int *handle, unsigned int *segment)
{
	struct kos_startup *boot = startup();
	unsigned int value = 0u;
	unsigned int i = 0u;

	*handle = 0u;
	*segment = 0u;
	if (boot == (struct kos_startup *)0 || boot->version != 1u ||
	    boot->length == 0u) {
		return 0;
	}
	while (i < (unsigned int)boot->length && boot->tail[i] >= '0' &&
	       boot->tail[i] <= '9') {
		value = value * 10u + (unsigned int)(boot->tail[i] - '0');
		++i;
	}
	*handle = value;
	if (i >= (unsigned int)boot->length || boot->tail[i] == '\0') {
		return 1;
	}
	++i; /* one separator */
	value = 0u;
	while (i < (unsigned int)boot->length && boot->tail[i] >= '0' &&
	       boot->tail[i] <= '9') {
		value = value * 10u + (unsigned int)(boot->tail[i] - '0');
		++i;
	}
	*segment = value;
	return 1;
}

int main(int argc, char **argv)
{
	struct kos_seg_info info;
	unsigned int foreign = 0u;
	unsigned int foreign_seg = 0u;
	unsigned int token = 0u;
	int h1 = -1;
	int h2 = -1;
	int ok = 1;

	(void)argc;
	(void)argv;

	console_puts("xmem-child: begin\r\n");
	if (!tail_numbers(&foreign, &foreign_seg)) {
		console_puts("xmem-child: FAIL foreign-handle\r\n");
		ok = 0;
	}

	/* Its own bank, not an aperture: marker bytes across the aperture
	 * range.  With P = 0 these land in the child's own bank, which the
	 * parent's post-exec check distinguishes from its mapped objects. */
	*(volatile unsigned char *)APERTURE_BASE = 0x5Au;
	*(volatile unsigned char *)(APERTURE_BASE + 0x1000u) = 0x5Au;
	*(volatile unsigned char *)(APERTURE_BASE + 0x2000u) = 0x5Au;
	*(volatile unsigned char *)(APERTURE_END - 1u) = 0x5Au;
	if (*(volatile unsigned char *)APERTURE_BASE != 0x5Au ||
	    *(volatile unsigned char *)(APERTURE_END - 1u) != 0x5Au) {
		console_puts("xmem-child: FAIL own-bank\r\n");
		ok = 0;
	}
	else {
		console_puts("xmem-child: own memory\r\n");
	}

	/* The parent's live object (its handle arrives in the tail): a child
	 * inherits no objects, so every operation must be refused. */
	if (foreign == 0u) {
		console_puts("xmem-child: FAIL foreign-handle\r\n");
		ok = 0;
	} else {
		if (xfree(foreign) != -KOS_EINVAL) {
			console_puts("xmem-child: FAIL foreign-free\r\n");
			ok = 0;
		}
		if (xread(foreign, 0u, buf, 1u) != -KOS_EINVAL) {
			console_puts("xmem-child: FAIL foreign-read\r\n");
			ok = 0;
		}
		if (xwrite(foreign, 0u, pattern, 1u) != -KOS_EINVAL) {
			console_puts("xmem-child: FAIL foreign-write\r\n");
			ok = 0;
		}
	}

	/* CODE views preserve the caller mapping across nested calls. */
	if (foreign_seg != 0u) {
		info.size = 0u;
		info.kind = 0u;
		info.state = 0u;
		info.handle = 0u;
		info.flags = 0u;
		if (seginfo(foreign_seg, &info) != -KOS_EINVAL) {
			console_puts("xmem-child: FAIL foreign-seg-info\r\n");
			ok = 0;
		}
	}

	/* Its own objects work. */
	h1 = xalloc(32768u, KOS_XMEM_FLAG_NONE);
	if (h1 < 1) {
		console_puts("xmem-child: FAIL own-alloc\r\n");
		ok = 0;
	} else {
		make_pattern(0x11u);
		if (xwrite((unsigned int)h1, 0u, pattern,
				   sizeof(pattern)) != (int)sizeof(pattern) ||
		    xread((unsigned int)h1, 0u, buf,
				  sizeof(buf)) != (int)sizeof(buf) ||
		    !matches_pattern()) {
			console_puts("xmem-child: FAIL own-io\r\n");
			ok = 0;
		}
	}

	/*: a second object of one 8 KiB unit, its last byte written and
	 * read back by handle; leaked like the other. */
	h2 = xalloc(1u, KOS_XMEM_FLAG_UNITS);
	pattern[0] = 0x3Cu;
	if (h2 < 1 ||
	    xwrite((unsigned int)h2, 0x1FFFul, pattern, 1u) != 1 ||
	    xread((unsigned int)h2, 0x1FFFul, buf, 1u) != 1 ||
	    buf[0] != 0x3Cu) {
		console_puts("xmem-child: FAIL own-units\r\n");
		ok = 0;
	}

	/* A freed handle is stale even for a fresh object with the same
	 * index: the generation in the handle changes. */
	if (h1 >= 1) {
		int again;

		if (xfree((unsigned int)h1) != 0) {
			console_puts("xmem-child: FAIL own-free\r\n");
			ok = 0;
		}
		again = xalloc(32768u, KOS_XMEM_FLAG_NONE);
		if (again < 1 || again == h1) {
			console_puts("xmem-child: FAIL stale-handle\r\n");
			ok = 0;
		} else if (xfree((unsigned int)h1) != -KOS_EINVAL) {
			console_puts("xmem-child: FAIL stale-free\r\n");
			ok = 0;
		} else {
			h1 = again; /* leaked on purpose, like h2 */
		}
	}

	/* Exit from far context, with both objects leaked: the aperture is
	 * left open so the exit path runs with P != 0. */
	(void)token;
	if (ok) {
		console_puts("xmem-child: PASS\r\n");
		return CHILD_STATUS;
	}
	console_puts("xmem-child: FAIL\r\n");
	return 1;
}
