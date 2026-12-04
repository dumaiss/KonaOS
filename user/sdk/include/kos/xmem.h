/* KonaOS SDK: extended-memory objects and views.
 *
 * The native allocation/copy/info and view wrappers return a non-negative
 * result or the negated native error code. Views show object pages in the
 * program's declared data zones; buffer identity follows the current mapping.
 */

#ifndef KOS_SDK_XMEM_H
#define KOS_SDK_XMEM_H

#include "kos/types.h"
#include "kos/xmem.h"

/* Reserve `size` bytes (KOS_XMEM_FLAG_*; on Mk2 with
 * KOS_XMEM_FLAG_UNITS `size` counts 8 KiB units, 1 to KOS_XMEM_MAX_UNITS,
 * for objects past 56 KiB).  Returns the object handle (>= 1) or -errno
 * (KOS_EINVAL for a bad size or flag, KOS_ENOSPC when no bank has room).
 * Contents are undefined. */
int xalloc(unsigned int size, unsigned int flags);

/* Release an object.  Returns 0 or -KOS_EINVAL (stale, foreign or
 * unknown handle). */
int xfree(unsigned int handle);

/* Copy `length` bytes between the object at `offset` and the program's
 * `buffer` (its bank follows the buffer-identity rule).  Returns the
 * bytes moved or -errno.  On Mk2 the offset is 24 bits, so any byte of
 * an object of up to 128 KiB is reachable (a larger offset is
 * -KOS_EINVAL); a request that leaves the object is -KOS_EINVAL before
 * any byte moves. */
int xread(unsigned int handle, unsigned long offset, void *buffer,
		  unsigned int length);
int xwrite(unsigned int handle, unsigned long offset,
		   const void *buffer, unsigned int length);

/* The object's logical description into `out`.  Returns 0 or -errno. */
int xinfo(unsigned int handle, struct kos_xmem_info *out);


/* Hand the machine to another personality (Zephyr-80 Mk2): the 64 KiB
 * space becomes `count` (KOS_PERSONALITY_PAGES) object pages, record n
 * at n * 2000h, and the CPU continues at `entry` there with interrupts
 * masked and IM 1, KonaOS's interrupt and NMI sources stopped.  It does
 * not return; leaving takes a reset.  A refused list returns -KOS_EINVAL
 * with KonaOS intact (a wrong count, a freed or foreign handle, a page
 * past its object). Video is the program's: it
 * leaves the display as the personality needs it before the call,
 * and nothing may draw on the console after that. */
int personality(const struct kos_personality_page *pages, unsigned char count,
		unsigned int entry);


/* Views (Zephyr-80 Mk2): a range of one of the program's objects shown in
 * one of its data zones (ZONES=, the generated zones.h names them).
 * `xview` prepares the view of `length` bytes from `offset` in zone
 * `zone` and fills `v`: its id, its zone, `ptr` where the offset appears
 * (the zone base + offset % 8 KiB) and `length` how many bytes from
 * there it shows (at most the request, the zone end and the object end).
 * Nothing is mapped yet.  Returns 0 or -errno (KOS_EINVAL for a bad
 * handle, zone, offset or a zero length; KOS_ENOSPC when every view of
 * the system is taken).
 *
 * `vopen` shows the view in its zone and `vclose` puts back what the zone
 * showed before (the view opened before it, or the program's own pages):
 * a zone's views stack, so the last one opened is the one closed.  Both
 * are register-only (no syscall) and return 0 or -errno (KOS_EBUSY for an
 * open view, or closing one that is not its zone's last opened;
 * KOS_EINVAL for a view that is not prepared or not open).  `v->ptr` and
 * `v->length` hold while `v` is the last view opened on its zone.
 * A prepared view opens and closes any number of times until `vfree`
 * releases it (KOS_EBUSY while it is open), its object is freed or the
 * program exits; `vfree` clears `v->id`.
 *
 * `vreplace(top, v)` shows `v` in the place of `top`, the last view
 * opened on their zone, in one register-only operation: the zone shows
 * `v`, `top` is closed and the view below it stays as it was, so a
 * program that pages through an object swaps one view for the next
 * without a close and an open.  It returns 0 or -errno: `v` is checked
 * as `vopen` checks it (KOS_EBUSY when it is open), KOS_EBUSY when `top`
 * is not the zone's last opened view and KOS_EINVAL when the zone shows
 * none or `v` is in another zone.
 *
 * Reading a file into a large object is one pass through a view:
 * `read(fd, v.ptr, v.length)`. */
struct kview {
	unsigned char id;
	unsigned char zone;
	void *ptr;
	unsigned int length;
};

int xview(unsigned int handle, unsigned long offset, unsigned int length,
	  unsigned char zone, struct kview *v);
int vopen(const struct kview *v);
int vclose(const struct kview *v);
int vreplace(const struct kview *top, const struct kview *v);
int vfree(struct kview *v);

#endif /* KOS_SDK_XMEM_H */
