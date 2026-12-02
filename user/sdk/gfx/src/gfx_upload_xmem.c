/* libgfx: an upload from an XMEM object (Zephyr-80 Mk2), a member of
 * its own.  The view is the caller's (struct gfx_xsrc): prepared at the
 * first byte a call needs and kept, closed, until a byte outside it is
 * asked for or gfx_upload_xmem_free. */
#include "kos.h"
#include "gfx_internal.h"

#if defined(KOS_BOARD_MK2)

void gfx_upload_xmem_free(struct gfx_xsrc *src)
{
	if (src->view.id != 0u) {
		(void)vfree(&src->view);
	}
}

int gfx_upload_xmem(struct gfx_xsrc *src, uint32_t at, uint16_t length)
{
	int done = 0;
	int result;
	uint16_t into;
	uint16_t n;

	while (length != 0u) {
		if (src->view.id != 0u &&
		    (at < src->view_at ||
		     at - src->view_at >= src->view.length)) {
			(void)vfree(&src->view);
		}
		if (src->view.id == 0u) {
			result = xview(src->handle, at, 0xFFFFu, src->zone,
				       &src->view);
			if (result < 0) {
				src->view.id = 0u;
				return result;
			}
			src->view_at = at;
		}
		result = vopen(&src->view);
		if (result < 0) {
			return result;
		}
		into = (uint16_t)(at - src->view_at);
		n = (uint16_t)(src->view.length - into);
		if (n > length) {
			n = length;
		}
		result = gfx_upload_write((const uint8_t *)src->view.ptr + into,
					  n);
		(void)vclose(&src->view);
		if (result < 0) {
			return result;
		}
		at += n;
		length = (uint16_t)(length - n);
		done += (int)n;
	}
	return done;
}

#endif /* KOS_BOARD_MK2 */
