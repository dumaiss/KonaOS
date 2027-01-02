/** Private APP custody shared by path and origin entry points. */
#ifndef KOS_APP_INTERNAL_H
#define KOS_APP_INTERNAL_H

#include "kos/app.h"

/** Open and verify into caller-owned stable storage, then collect its extent. */
int app_open_checked(kres_container *c, const char *path, struct app_extent *extent);

/** Bounds of a named program in an open, sealed container. */
int app_range(kres_container *c, const char *name, uint8_t length, struct app_extent *extent);

#endif
