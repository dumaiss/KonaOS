/* KonaOS SDK: executable segments and whole-file loading.
 *
 * Every segment is a process-owned object. CODE segments (OVERLAYS=) run
 * in CODE zones through permanent veneers or __banked calls, preserving
 * the calling convention. Bound DATA segments (DATASEGS=) are shown with
 * seginfo, xview and vopen. A BLOBS= payload is read by blob's handle.
 * A refused activation or veneer nesting beyond sixteen ends the program
 * with KOS_EFAULT. Loader segment objects are released only at exit.
 */

#ifndef KOS_SDK_SEG_H
#define KOS_SDK_SEG_H

#include "kos/types.h"
#include "kos/seg.h"

/* Describe container segment `segment` (1..count) into `out`.  Returns 0
 * or -errno (KOS_EINVAL for an id outside the caller's own container or
 * a bad record pointer). */
int seginfo(unsigned int segment, struct kos_seg_info *out);


/* The handle of the n-th `BLOBS` file (1-based), for `xread`/`xwrite`
 * with offsets, or -errno (KOS_EINVAL for no such file). */
int blob(unsigned int n);

/* Load the whole file at `path` into a new object and return its handle,
 * or -errno: KOS_EINVAL for a bad flag or an empty/unreadable file,
 * KOS_ENOSPC when the file is over 32 KiB or no object space remains.
 * `flags` is KOS_XMEM_FLAG_NONE. A view shows any object.  Nothing is left behind on failure. */
int xload(const char *path, unsigned int flags);

#endif /* KOS_SDK_SEG_H */
