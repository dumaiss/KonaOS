/**
 * mouse.c: SDK implementation/contracts. Public declarations own
 * caller-facing behavior; definitions document local state and ordering.
 */

#include "kos.h"

#include "kos/mouse.h"
#include "kos/protocol.h"

_Static_assert(sizeof(struct mouse_report) == KMOUSE_REPORT_LEN,
	       "struct mouse_report is the controller's report layout");

/**
 *  Bind /dev/input/mouse, validate MOUSE type and return owned handle.
 * @see user/sdk/include/kos/mouse.h for caller contract.
 */
int mouse_open(void)
{
	unsigned char type = 0u;
	int handle = bind("/dev/input/mouse", 0u, &type);

	if (handle < 0) {
		return handle;
	}
	if (type != KOS_TYPE_MOUSE) {
		(void)unbind((unsigned char)handle);
		return -KOS_EINVAL;
	}
	return handle;
}

/**
 *  Require nonnull writable nine-byte report; issue MOUSE READ with the report
 * as the request's OUT buffer, which the driver fills.
 * @see user/sdk/include/kos/mouse.h for caller contract.
 */
static int mouse_request(int handle, struct mouse_report *r, uint8_t op)
{
	struct kos_msg msg;
	int result;

	if (handle <= 0 || handle > 255 || r == (struct mouse_report *)0) {
		return -KOS_EINVAL;
	}
	msg.op = op;
	msg.de = 0u;
	msg.hl = 0u;
	msg.buffer = r;
	msg.word = KOS_IPC_BUF_WORD(KOS_IPC_DIR_OUT, KMOUSE_REPORT_LEN);
	result = kos_call((unsigned char)handle, &msg);
	return result;
}

/** Preserve the original nine-byte operation and zero success result. */
int mouse_read(int handle, struct mouse_report *r)
{
	return mouse_request(handle, r, KMOUSE_OP_READ);
}

/** Return the released edge set separately from the original report. */
int mouse_read_edges(int handle, struct mouse_report *r)
{
	return mouse_request(handle, r, KMOUSE_OP_READ_EDGES);
}

/** Select the concrete live tag for subsequent mixed waits. */
int mouse_notify(int handle, uint8_t enable)
{
	if (handle <= 0 || handle > 255) return -KOS_EINVAL;
	return channel_control((uint8_t)handle, enable ? KOS_MOUSE_NOTIFY_ON :
			       KOS_MOUSE_NOTIFY_OFF);
}

/**
 *  Require nonnull mutable tracker and width/height>=1.
 * @see user/sdk/include/kos/mouse.h for caller contract.
 */
void mouse_init(struct mouse *m, int handle, int width, int height)
{
	m->handle = handle;
	m->width = width;
	m->height = height;
	m->x = (int)((unsigned int)width >> 1);
	m->y = (int)((unsigned int)height >> 1);
	m->wheel = 0;
	m->buttons = 0u;
	m->pressed = m->released = 0u;
	m->present = 0u;
}

/**
 * Require0<=at<size with positive size. Clamp signed delta to0..size-1 without
 * positive overflow by comparing distance first; negative addition stays
 * representable under invariant. Return coordinate, no mutation.
 */
static int mouse_clamp(int at, int delta, int size)
{
	if (delta < 0) {
		at += delta;
		return at < 0 ? 0 : at;
	}
	if (delta >= size - at) {
		return size - 1;
	}
	return at + delta;
}

/**
 *  Require valid initialized mutable tracker and live borrowed handle.
 * @see user/sdk/include/kos/mouse.h for caller contract.
 *
 * Implementation walkthrough:
 * 1. Reject read error before changing tracker fields.
 * 2. Compute clamped candidate coordinates/presence and change predicate
 * before publication.
 * 3. Commit coordinates and accumulated wheel/pressed together in
 * foreground order; caller prevents reentry.
 */
int mouse_track(struct mouse *m)
{
	struct mouse_report r;
	int result = mouse_read_edges(m->handle, &r);
	int x;
	int y;
	uint8_t present;
	uint8_t changed;

	/* Phase 1 — Reject read error before changing tracker fields. */
	if (result < 0) {
		return result;
	}
	/* Phase 2 — Compute clamped candidate coordinates/presence and
	 * change predicate before publication. */
	x = m->x;
	y = m->y;
	if (r.dx != 0) {
		x = mouse_clamp(x, r.dx, m->width);
	}
	if (r.dy != 0) {
		y = mouse_clamp(y, r.dy, m->height);
	}
	present = (r.flags & MOUSE_PRESENT) != 0u ? 1u : 0u;
	changed = (uint8_t)(x != m->x || y != m->y || r.wheel != 0 ||
			    result != 0 || r.pressed != 0u || r.buttons != m->buttons ||
			    present != m->present);
	/* Phase 3 — Commit coordinates and accumulated wheel/pressed
	 * together in foreground order; caller prevents reentry. */
	m->x = x;
	m->y = y;
	m->wheel += r.wheel;
	m->pressed |= r.pressed;
	m->released |= (uint8_t)result;
	m->buttons = r.buttons;
	m->present = present;
	return changed;
}
