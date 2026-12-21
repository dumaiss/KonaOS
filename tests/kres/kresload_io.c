/* Permanent KRES I/O callbacks. The cache and report loops may move. */
#include "kos.h"
#include "kos/kres.h"
#include "kos/kres_konaos.h"
#include "kresload_io.h"

/* --- the counting adapter: every read through it is counted ----------- */

unsigned int reads;

static int count_open(void *ctx, const char *path, unsigned int flags)
{
	return kres_io_konaos_read.open(ctx, path, flags);
}

static int count_close(void *ctx)
{
	return kres_io_konaos_read.close(ctx);
}

static int count_size(void *ctx, uint32_t *out)
{
	return kres_io_konaos_read.size(ctx, out);
}

static int count_read(void *ctx, void *buf, unsigned int size)
{
	++reads;
	return kres_io_konaos_read.read(ctx, buf, size);
}

static int count_seek(void *ctx, uint32_t offset)
{
	return kres_io_konaos_read.seek(ctx, offset);
}

static int count_sync(void *ctx)
{
	return kres_io_konaos_read.sync(ctx);
}

const struct kres_io count_io = {
	count_open, count_close, count_size, count_read,
	(int (*)(void *, const void *, unsigned int))0,
	count_seek, count_sync,
	(int (*)(void *, uint32_t))0,
	(int (*)(void *, const char *, const char *))0,
	(int (*)(void *, const char *))0,
};
