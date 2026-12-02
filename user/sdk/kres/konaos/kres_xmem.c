/* KRES: the KonaOS edition's XMEM destinations (libkres member).
 *
 * The catalog cache's span over an XMEM object (xread/xwrite at the
 * caller's base offset; on Zephyr-80 Mk2 also shown through a view, so
 * the cache is built in place), and on Zephyr-80 Mk2 the stepwise loader's
 * XMEM destination: a view of the object prepared in the caller's data
 * zone, opened and closed inside every step (a zone's views stack, so
 * the loader leaves the zone as it found it between steps), prepared
 * again when the load crosses the view's end and, with KRES_XLOAD_KEEP,
 * kept after the last step until kres_load_cancel; a step whose bytes
 * stay shown (kres_xload_show); a whole resource into an object
 * (kres_xget).
 */

#include "kos.h"

#include "kos/kres.h"
#include "kos/kres_konaos.h"
#include "kos/errno.h"

#include "kres_internal.h"

/* The object offset: 24 bits on Zephyr-80 Mk2, 16 on Zephyr-80. */
#if defined(KOS_BOARD_MK2)
#define XSPAN_AT(x, offset) ((unsigned long)((x)->base + (offset)))
#else
#define XSPAN_AT(x, offset) ((unsigned int)((x)->base + (offset)))
#endif

static int span_xmem_get(void *ctx, uint32_t offset, void *dst,
			 uint16_t len)
{
	const struct kres_xspan *x = (const struct kres_xspan *)ctx;
	int result = xread(x->handle, XSPAN_AT(x, offset), dst, len);

	return result < 0 ? result : 0;
}

static int span_xmem_put(void *ctx, uint32_t offset, const void *src,
			 uint16_t len)
{
	const struct kres_xspan *x = (const struct kres_xspan *)ctx;
	int result = xwrite(x->handle, XSPAN_AT(x, offset), src, len);

	return result < 0 ? result : 0;
}

const struct kres_span kres_span_xmem = { span_xmem_get, span_xmem_put,
					  0, 0 };

#if defined(KOS_BOARD_MK2)

/* The object's bytes shown through a view in the span's zone, prepared
 * and opened by the map, closed and freed by the unmap. */
static uint8_t *span_xview_map(void *ctx, uint32_t offset, uint16_t *len)
{
	struct kres_xspan *x = (struct kres_xspan *)ctx;

	if (xview(x->handle, XSPAN_AT(x, offset), *len, x->zone,
		  &x->view) < 0) {
		x->view.id = 0u;
		return (uint8_t *)0;
	}
	if (vopen(&x->view) < 0) {
		(void)vfree(&x->view);
		return (uint8_t *)0;
	}
	*len = (uint16_t)x->view.length;
	return (uint8_t *)x->view.ptr;
}

static void span_xview_unmap(void *ctx)
{
	struct kres_xspan *x = (struct kres_xspan *)ctx;

	(void)vclose(&x->view);
	(void)vfree(&x->view);
}

const struct kres_span kres_span_xview = { span_xmem_get, span_xmem_put,
					   span_xview_map, span_xview_unmap };

static int xload_window(struct kres_load *l, uint8_t op, uint16_t *room)
{
	struct kres_xload *x = (struct kres_xload *)l;
	uint32_t at;
	int result;

	if (op == KRES_WINDOW_CLOSE) {
		return vclose(&x->view);
	}
	if (op == KRES_WINDOW_END && (x->flags & KRES_XLOAD_KEEP) != 0u) {
		return 0; /* kept for the caller until kres_load_cancel */
	}
	if (op >= KRES_WINDOW_RELEASE) {
		if (x->view.id != 0u) {
			(void)vfree(&x->view);
		}
		return 0;
	}
	/* The next byte's object offset; the view shows
	 * [view_at, view_at + view.length). */
	at = x->origin + (x->length - l->left);
	if (x->view.id != 0u &&
	    (at < x->view_at || at - x->view_at >= x->view.length)) {
		(void)vfree(&x->view);
	}
	if (x->view.id == 0u) {
		uint32_t want = l->left;

		if (want > 0xFFFFu) {
			want = 0xFFFFu; /* the zone clips it */
		}
		result = xview(x->handle, at, (unsigned int)want, x->zone,
			       &x->view);
		if (result < 0) {
			return result;
		}
		x->view_at = at;
	}
	result = vopen(&x->view);
	if (result < 0) {
		return result;
	}
	{
		uint16_t into = (uint16_t)(at - x->view_at);

		l->dst = (uint8_t *)x->view.ptr + into;
		*room = (uint16_t)(x->view.length - into);
	}
	return 0;
}

int kres_xload_begin(struct kres_xload *x, const kres_resource *r,
		     uint32_t offset, uint32_t length, unsigned int handle,
		     uint32_t at, unsigned char zone, unsigned char flags)
{
	int result = kres_load_range(&x->load, r, offset, length);

	if (result < 0) {
		return result;
	}
	x->handle = handle;
	x->origin = at;
	x->length = length;
	x->view_at = 0u;
	x->zone = zone;
	x->flags = flags;
	x->view.id = 0u;
	x->load.window = xload_window;
	return 0;
}

int kres_xload_show(struct kres_xload *x, uint16_t max,
		    const uint8_t **data)
{
	int got = kres_load_step(&x->load, max);
	int result;

	if (got > 0) {
		result = vopen(&x->view);
		if (result < 0) {
			return result;
		}
		*data = x->load.dst - got;
	}
	return got;
}

int kres_xget(kres_container *c, const char *name, unsigned int handle,
	      uint32_t at, uint16_t max, unsigned char zone)
{
	kres_resource r;
	struct kres_xload x;
	int result = kres_get(c, name, &r, KRES_OPEN_READ);

	if (result < 0) {
		return result;
	}
	if (r.used_bytes > (uint32_t)max || r.used_bytes > 0x7FFFu) {
		result = -KOS_ENOSPC;
	} else if (r.used_bytes != 0u) {
		result = kres_xload_begin(&x, &r, 0u, r.used_bytes, handle, at,
					  zone, 0u);
		while (result > 0 || (result == 0 && x.load.left != 0u)) {
			result = kres_load_step(&x.load, 0x7FFFu);
		}
		if (result < 0) {
			(void)kres_load_cancel(&x.load);
		} else {
			result = (int)r.used_bytes;
		}
	}
	(void)kres_rclose(&r);
	return result;
}

#endif /* KOS_BOARD_MK2 */
