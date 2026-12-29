/** Copying one file, with a comparison at the end. */
#include "files.h"

#define CHUNK 512u
static uint8_t one[CHUNK], two[CHUNK];

/** The gauge has at most 40 steps, because each one is a message. */
static uint8_t shift, last;
static int turn(uint32_t done)
{
	uint8_t now = (uint8_t)(done >> shift);

	if (now == last) return 0;
	last = now;
	return kv_progress(now, 0);
}

/** Read exactly n bytes. */
static int need(int file, uint8_t *to, uint16_t n)
{
	int rc = read(file, to, n);

	return rc < 0 ? rc : (uint16_t)rc == n ? 0 : -KOS_EIO;
}

static int transfer(int from, int to, uint32_t size, uint8_t check)
{
	uint32_t done = 0;
	uint16_t n;
	int rc = 0;

	while (!rc && done < size) {
		n = size - done < CHUNK ? (uint16_t)(size - done) : CHUNK;
		rc = need(from, one, n);
		if (rc) break;
		if (check) {
			rc = need(to, two, n);
			if (!rc && memcmp(one, two, n)) rc = DIFFERENT;
		} else {
			rc = write(to, one, n);
			if (rc >= 0) rc = (uint16_t)rc == n ? 0 : -KOS_ENOSPC;
		}
		done += n;
		if (!rc) rc = turn(done);
	}
	return rc;
}

/**
 * Implementation walkthrough:
 * 1. Refuse an existing target when it is created, not before.
 * 2. Write, and close, which can fail like a write.
 * 3. Read both files again and compare them.
 * 4. Delete the target unless everything went well. It is always the file
 *    that this copy has created.
 */
int copy_file(const char *from, const char *to)
{
	struct kfs_stat info;
	int a, b, rc = stat(from, &info), closed;

	/* Phase 1. */
	if (rc) return rc;
	for (shift = 0; info.size >> shift > 40; ++shift) ;
	last = 0;
	a = open(from, KFS_O_READ);
	if (a < 0) return a;
	b = open(to, KFS_O_WRITE | KFS_O_CREATE | KFS_O_EXCL);
	if (b < 0) {
		(void)close(a);
		return b;
	}
	/* Phase 2. The copy also works without its window. */
	(void)kv_progress_open("Copying", info.size ? (uint16_t)(info.size >> shift) : 1);
	rc = kv_progress(0, "Writing...");
	if (!rc) rc = transfer(a, b, info.size, 0);
	if (!rc) rc = sync(b);
	closed = close(b);
	if (!rc) rc = closed;
	/* Phase 3. */
	if (!rc) {
		last = 0;
		rc = kv_progress(0, "Comparing...");
		if (!rc) rc = (int)seek(a, 0, KFS_SEEK_SET);
		b = rc ? rc : open(to, KFS_O_READ);
		if (rc || b < 0) rc = b;
		else {
			rc = transfer(a, b, info.size, 1);
			(void)close(b);
		}
	}
	(void)close(a);
	kv_progress_close();
	/* Phase 4. */
	if (rc) (void)unlink(to);
	return rc;
}
