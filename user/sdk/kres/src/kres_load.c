/* KRES core: the stepwise loader (libkres member).
 *
 * A resource range straight into the caller's memory, or into a
 * destination window (the KonaOS edition's XMEM views), a bounded step
 * at a time: each step seeks to its own position and reads at most its
 * bound directly into the destination.
 */

#include "kres_internal.h"

#define LOAD_STEP_MAX 0x7FFFu

int kres_load_range(struct kres_load *l, const kres_resource *r,
		    uint32_t offset, uint32_t length)
{
	if (l == (struct kres_load *)0 || r == (const kres_resource *)0 ||
	    r->open == 0u || r->container == (kres_container *)0 ||
	    r->container->opened == 0u || length == 0u ||
	    offset > r->used_bytes || length > r->used_bytes - offset) {
		return -KOS_EINVAL;
	}
	l->container = r->container;
	l->at = kres_record_offset(r->start_record) + offset;
	l->left = length;
	l->dst = (uint8_t *)0;
	l->window = (int (*)(struct kres_load *, uint8_t, uint16_t *))0;
	return 0;
}

int kres_load_begin(struct kres_load *l, const kres_resource *r,
		    uint32_t offset, uint32_t length, void *dst)
{
	int result;

	if (dst == (void *)0) {
		return -KOS_EINVAL;
	}
	result = kres_load_range(l, r, offset, length);
	if (result == 0) {
		l->dst = (uint8_t *)dst;
	}
	return result;
}

int kres_load_step(struct kres_load *l, uint16_t max)
{
	uint16_t room = LOAD_STEP_MAX;
	uint16_t got = 0u;
	int result;

	if (l == (struct kres_load *)0 || max == 0u || max > LOAD_STEP_MAX) {
		return -KOS_EINVAL;
	}
	if (l->left == 0u) {
		return 0; /* complete */
	}
	if (l->container == (kres_container *)0 ||
	    l->container->opened == 0u) {
		return -KOS_EINVAL;
	}
	if (l->window != (int (*)(struct kres_load *, uint8_t,
				  uint16_t *))0) {
		result = l->window(l, KRES_WINDOW_OPEN, &room);
		if (result < 0) {
			return result;
		}
	}
	if (max > room) {
		max = room;
	}
	if ((uint32_t)max > l->left) {
		max = (uint16_t)l->left;
	}
	result = kres_io->seek(l->container->io_ctx, l->at);
	while (result >= 0 && got < max) {
		result = kres_io->read(l->container->io_ctx, l->dst + got,
				       (uint16_t)(max - got));
		if (result == 0) {
			result = -KOS_EIO; /* the file ended early */
		}
		if (result > 0) {
			got = (uint16_t)(got + (uint16_t)result);
		}
	}
	if (l->window != (int (*)(struct kres_load *, uint8_t,
				  uint16_t *))0) {
		(void)l->window(l, KRES_WINDOW_CLOSE, &room);
	}
	if (result < 0) {
		return result; /* the step is repeated whole */
	}
	l->at += got;
	l->left -= got;
	l->dst += got;
	if (l->left == 0u) {
		/* Complete: the window may keep its destination shown until
		 * kres_load_cancel. */
		if (l->window != (int (*)(struct kres_load *, uint8_t,
					  uint16_t *))0) {
			(void)l->window(l, KRES_WINDOW_END, &room);
		}
		l->container = (kres_container *)0;
	}
	return (int)got;
}

int kres_load_cancel(struct kres_load *l)
{
	if (l == (struct kres_load *)0) {
		return -KOS_EINVAL;
	}
	if (l->window != (int (*)(struct kres_load *, uint8_t,
				  uint16_t *))0) {
		(void)l->window(l, KRES_WINDOW_RELEASE, (uint16_t *)0);
	}
	l->container = (kres_container *)0;
	l->left = 0u;
	l->dst = (uint8_t *)0;
	return 0;
}
