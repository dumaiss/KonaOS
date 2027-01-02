/** The program of an APP that the desktop starts. */
#include "internal.h"
#include "kres_internal.h"

int app_resolve_desktop(const char *path, struct app_extent *result)
{
	kres_container c;
	struct app_extent extent;
	uint16_t pos;
	int rc, closed;

	if (!result) return -KOS_EINVAL;
	rc = app_open_checked(&c, path, &extent);
	if (rc < 0) return rc;
	rc = kres_search(&c, "KVIEW.Z80", 9u, &pos);
	if (rc > 0) {
		rc = app_range(&c, "KVIEW.Z80", 9u, &extent);
		extent.type = APP_KVIEW;
	}
	closed = kres_close_verified(&c);
	if (!rc) rc = closed;
	if (rc == -KOS_ENOENT || rc == -KOS_ENODEV) return -KOS_ESTALE;
	if (!rc) *result = extent;
	return rc;
}
