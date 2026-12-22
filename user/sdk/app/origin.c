/** Resolve a running program's own container after a directory change. */
#include "kos.h"
#include "internal.h"

/** Leave the verified read handle solely with its calling application. */
int app_open_self(kres_container *c)
{
	char path[KOS_PATH_MAX];
	struct app_extent extent;
	int rc;

	if (!c) return -KOS_EINVAL;
	rc = kos_exec_origin(path, sizeof path);
	if (rc < 0) return rc;
	return app_open_checked(c, path, &extent);
}
