/** The shared clipboard. Contracts are in kos/clip.h. */
#include "kos.h"
#include "kos/clip.h"

#define LENGTH 4u /* its place in the header */

/** Open the page and read the length. Return the handle. A page with another
 * signature or a length that makes no sense is empty. */
static int begin(uint16_t *length)
{
	struct clip_header h;
	int page = xopen(CLIP_NAME), rc;

	if (page < 0) return page;
	rc = xread((unsigned int)page, 0, &h, sizeof h);
	if (rc < 0) {
		(void)xfree((unsigned int)page);
		return rc;
	}
	*length = memcmp(h.signature, "KC01", 4) || h.length > CLIP_MOST ? 0 : h.length;
	return page;
}

int clip_length(void)
{
	uint16_t length;
	int page = begin(&length);

	if (page < 0) return page;
	(void)xfree((unsigned int)page);
	return (int)length;
}

int clip_write(uint16_t from, const void *text, uint16_t length)
{
	uint16_t had, now = 0;
	int page, rc = 0;

	if (from > CLIP_MOST || length > CLIP_MOST - from) return -KOS_ENOSPC;
	page = begin(&had);
	if (page < 0) return page;
	/* A reader in between finds an empty text or the old part. */
	if (!from) rc = xwrite((unsigned int)page, LENGTH, &now, 2);
	else if (from != had) rc = -KOS_ESTALE;
	if (rc >= 0) rc = xwrite((unsigned int)page, CLIP_TEXT + from, text, length);
	now = from + length;
	if (rc >= 0) rc = xwrite((unsigned int)page, LENGTH, &now, 2);
	(void)xfree((unsigned int)page);
	return rc < 0 ? rc : 0;
}

int clip_read(uint16_t from, void *text, uint16_t room)
{
	uint16_t length;
	int page = begin(&length), rc;

	if (page < 0) return page;
	length = from < length ? length - from : 0;
	if (length > room) length = room;
	/* from can be outside the page. */
	rc = length ? xread((unsigned int)page, CLIP_TEXT + from, text, length) : 0;
	(void)xfree((unsigned int)page);
	return rc < 0 ? rc : (int)length;
}
