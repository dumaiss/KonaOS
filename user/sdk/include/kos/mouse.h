/**
 * mouse.h: SDK implementation/contracts. Public declarations own
 * caller-facing behavior; definitions document local state and ordering.
 */

#ifndef KOS_SDK_MOUSE_H
#define KOS_SDK_MOUSE_H

#include "kos/types.h"
#include "kos/errno.h"

/* `flags`: a second HID interface is mounted, and its reports decode as
 * the mouse.  0 means no mouse. */
#define MOUSE_MOUNTED 0x01u
#define MOUSE_PRESENT 0x02u

/* `buttons` and `pressed`. */
#define MOUSE_LEFT    0x01u
#define MOUSE_RIGHT   0x02u
#define MOUSE_MIDDLE  0x04u

/**
 * Nine-byte packed controller report:flags/buttons/pressed then
 * signed16dx/dy/wheel. Reading consumes controller deltas/edges; caller owns
 * reply copy, high-level tracker is separate state. SDCC layout is
 * packed without inserted field padding; multibyte fields are little-endian.
 * Size/offset assertions pin the layout where present. This record owns no
 * allocation.
 */
struct mouse_report {
	uint8_t flags;
	uint8_t buttons;
	uint8_t pressed;
	int16_t dx;
	int16_t dy;
	int16_t wheel;
};

/**
 * Caller-owned mutable mouse tracker borrowing a live handle. x/y remain in
 * positive width/height bounds after valid init/track, pressed accumulates
 * until caller clears, wheel signed total can overflow. Record/handle outlive
 * tracking; no close is performed by helpers.
 */
struct mouse {
	int handle;
	int x;
	int y;
	int width;
	int height;
	int wheel;
	uint8_t buttons;
	uint8_t pressed;
	uint8_t present;
	uint8_t released; /* accumulated falling edges, clear after use */
};

/**
 * Bind /dev/input/mouse, validate MOUSE type and return owned
 * handle. Wrong type attempts unbind ignoring result and returns EINVAL;
 * caller releases the live handle with unbind or process exit. Report
 * acquisition and tracking require no VIDEO channel or visible pointer.
 */
int mouse_open(void);

/**
 * Require a live mouse handle and a writable nine-byte report. A null
 * report or handle outside 1..255 gives -KOS_EINVAL. Issue MOUSE READ once
 * into that report. Return 0 or a negative error. Reading consumes motion
 * and press edges. An all-zero report can mean absence, a down link or
 * backoff. Do not assume that the controller answered.
 */
int mouse_read(int handle, struct mouse_report *r);

/** Same report as mouse_read. Return released-button bits, zero on
 * older firmware, or a negative error. Press and release sets are
 * independent. They preserve neither order nor multiplicity. */
int mouse_read_edges(int handle, struct mouse_report *r);

/** Claim (enable nonzero) or release readiness on one live mouse tag.
 * Repeating the claim is harmless. A different claimant gives -EBUSY.
 * Invalid or unrelated tags give -EINVAL. Closing the channel or exiting
 * releases it. Success confirms logical ownership, not physical presence.
 * A later POINTER without a claim can select the caller's sole tag. */
int mouse_notify(int handle, uint8_t enable);

/**
 * Require nonnull mutable tracker and width/height>=1. Store borrowed
 * handle/dimensions, center coordinates, clear wheel/buttons/pressed/released/present.
 * Does not validate/bind/close handle; caller keeps it alive and clears
 * accumulated pressed and released bits when consumed.
 */
void mouse_init(struct mouse *m, int handle, int width, int height);

/**
 * Require valid initialized mutable tracker and live borrowed handle. Read
 * report; on error leave tracker unchanged. Clamp motion, accumulate wheel and
 * both edge sets, replace buttons/presence and return1 if changed else0. Signed wheel
 * total can overflow; caller bounds accumulation, state is not reentrant.
 */
int mouse_track(struct mouse *m);

/* Logical pixel bounds for console_pointer. Raw mouse tracking works
 * independently of display ownership and may use other bounds. */
#define POINTER_WIDTH  510
#define POINTER_HEIGHT 208

#endif /* KOS_SDK_MOUSE_H */
