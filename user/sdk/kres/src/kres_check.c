/** KRES verify operation for the installed adapter context. */
#include "kres_internal.h"

/** Verify using the installed context and close after verification. */
int kres_verify(const char *path, struct kres_usage *usage)
{
	kres_container c;
	int result;

	if (!kres_io || !path) return -KOS_EINVAL;
	result = kres_io->open(kres_ctx, path, KRES_OPEN_READ);
	if (result < 0) return result;
	memset(&c, 0, sizeof(c));
	c.io_ctx = kres_ctx;
	c.opened = 1u;
	result = kres_verify_source(&c, usage);
	(void)kres_close_verified(&c);
	return result;
}
