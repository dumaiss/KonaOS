/** Windows on the KView desktop: the shared page and the client library.
 *
 * A program connects once, then owns up to KV_WINDOWS_EACH windows. KView
 * draws and moves them. The program keeps its own record of what it wants.
 * All calls belong to the main flow, outside callbacks. */
#ifndef KOS_SDK_DESKTOP_H
#define KOS_SDK_DESKTOP_H

#include "kos/types.h"
#include "kos/errno.h"
#include "kos/process.h"

/* --- The page, format 1.0. Little-endian, no padding ----------------- */
#define KV_NAME "KVIEW"
#define KV_PAGE_BYTES 8192u
#define KV_MAJOR 1u
#define KV_MINOR 0u
#define KV_CLIENTS 6u

struct kv_header {
	char signature[4]; /* KV01 */
	uint8_t major, minor;
	struct kos_pid desktop;
	uint8_t slots;
	uint16_t width, height;
	uint8_t away; /* one while another program has the screen */
};

/** One row for each process slot. A writer clears its request number,
 * writes its other fields and stores the new number last. */
struct kv_row {
	uint32_t generation;
	uint8_t operation, request;
	uint32_t answered_generation;
	uint8_t result, answered;
};
#define KV_ROWS 0x0080u
#define KV_CONNECT 1u
#define KV_DISCONNECT 2u
#define KV_CLOSED 0x80u
#define KV_FULL 0x81u
#define KV_INVALID 0x82u

/** The sender writes the first two fields, the receiver the third. */
struct kv_ring {
	uint8_t write_count, want_space, read_count, reserved[13];
};
#define KV_DATA_BYTES 12u
struct kv_packet {
	uint8_t op, length;
	uint16_t request; /* returned in the reply, zero for an event */
	union {
		uint8_t b[KV_DATA_BYTES];
		uint16_t w[KV_DATA_BYTES / 2u];
	} data;
};
#define KV_SLOT(n) (0x0800u + ((uint16_t)(n) << 10))
#define KV_COMMANDS 0x000u /* offsets inside a client slot */
#define KV_EVENTS 0x050u
#define KV_TEXT 0x0E0u
#define KV_SLOT_BYTES 0x400u
#define KV_COMMAND_PLACES 4u
#define KV_EVENT_PLACES 8u

#if defined(__SDCC)
_Static_assert(sizeof(struct kv_header) == 17u, "desktop header");
_Static_assert(sizeof(struct kv_row) == 12u, "registration row");
_Static_assert(sizeof(struct kv_ring) == 16u, "ring header");
_Static_assert(sizeof(struct kv_packet) == 16u, "packet");
_Static_assert(KV_EVENTS == 16u + KV_COMMAND_PLACES * 16u, "command ring");
_Static_assert(KV_TEXT == KV_EVENTS + 16u + KV_EVENT_PLACES * 16u, "event ring");
#endif

/** Notification bits. The program is free to use 80h itself. */
#define KV_MAIL 0x10u
#define KV_SPACE 0x20u
#define KV_REG 0x40u

/* --- Operations ------------------------------------------------------ */
#define KV_PING 0x01u
#define KV_PONG 0x02u
#define KV_CREATE_WINDOW 0x10u /* id, x, y, width, height, flags: w[0..5] */
#define KV_SET_TITLE 0x11u     /* id, offset in the client slot or zero */
#define KV_SHOW 0x12u          /* id */
#define KV_CLOSE 0x13u         /* id */
#define KV_RESULT 0x80u        /* id, original operation b[2], status b[3] */
#define KV_CLOSE_REQUEST 0x81u /* id */
#define KV_MOVED 0x82u         /* id, x, y */
#define KV_FOCUS 0x83u         /* id, active b[2] */

/** Status of a window command. */
#define KV_OK 0
#define KV_BAD 1       /* wrong number, size, title or flag */
#define KV_UNKNOWN 2   /* no such window */
#define KV_DUPLICATE 3 /* the number is in use */
#define KV_NO_ROOM 4   /* this program, or the desktop, has no more room */

#define KV_WINDOWS_EACH 4u
#define KV_WINDOWS_ALL 8u
#define KV_TITLE_MAX 63u
#define KV_MIN_WIDTH 80u
#define KV_MIN_HEIGHT 32u

/* --- Connection ------------------------------------------------------ */

/** Connect this program to the running desktop. Name a DATA zone of at
 * least one page from the generated zones.h. The library maps the shared
 * page there only inside its own calls, so the zone is free in between. Do
 * not leave a view open in it across a call here.
 * Return zero, -KOS_ENOENT without a desktop, -KOS_ENOTSUP for another
 * version of the page, -KOS_ENOSPC if all places are taken, -KOS_EBUSY if
 * already connected, or the error of a memory call.
 * -KOS_EHELD means that the desktop has given the screen away and cannot
 * answer, usually because it is waiting for this very program. Then end
 * with status KV_RESTART: the desktop starts the program again beside
 * itself, with the same arguments. */
#define KV_RESTART 0x4B52
int kv_connect(uint8_t zone);

/** Leave. The desktop closes all windows of this program. Harmless when not
 * connected. A program that simply ends need not call this. */
void kv_disconnect(void);

/** Copy the header that kv_connect checked: screen size and identity. */
extern struct kv_header kv_desktop;

/** Send one packet and wait for its reply, which replaces it. Set op, length
 * and data. Events that arrive meanwhile are kept for kv_event.
 * Return zero, -KOS_ENOSPC if too many events are waiting (read them, then
 * repeat, nothing was sent), -KOS_EINVAL for more than 12 bytes,
 * -KOS_ENODEV without a connection, or -KOS_ESTALE when the desktop has just
 * gone. After ESTALE the connection is closed. Save your work and end: the
 * next desktop cannot start before all programs have ended. */
int kv_call(struct kv_packet *packet);

/** Take the next event without waiting. Return one with an event, zero
 * without, or a negative error as for kv_call. */
int kv_event(struct kv_packet *event);

/** Sleep until an event may be waiting or one of your own reasons exists.
 * Reasons, limits and results are those of kos_wait_any without input. The
 * result contains KV_MAIL when kv_event should be called. Reasons that
 * arrived during another call here are reported, too. With a limit the
 * result can be zero early: look again. Negative as for
 * kv_call. Always use this instead of kos_wait_any while connected. */
int kv_wait(uint8_t mask, uint16_t ticks);

/* --- Windows --------------------------------------------------------- */

/** Create a hidden window without a title. Choose a number from 1 to 65535
 * and do not use it again for a later window. The rectangle is the outer
 * frame: width even from KV_MIN_WIDTH, height from KV_MIN_HEIGHT, both at
 * most the free desktop. A window off the desktop is moved onto it and
 * KV_MOVED tells where. All four calls return KV_OK, another positive
 * status, or a negative error as for kv_call. */
int kv_create(uint16_t id, uint16_t x, uint16_t y, uint16_t width, uint16_t height);
/** Set the title, at most KV_TITLE_MAX characters of CP850. A longer one is
 * KV_BAD. */
int kv_title(uint16_t id, const char *title);
/** Show a window, or bring a visible one to the front. It gets the focus. */
int kv_show(uint16_t id);
/** Destroy a window. This is also the answer that accepts KV_CLOSE_REQUEST. */
int kv_close(uint16_t id);

#endif
