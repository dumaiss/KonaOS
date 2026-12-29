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
#define KV_SET_WIDGETS 0x20u   /* window, offset, length, records b[6] */
#define KV_UPDATE 0x21u        /* window, id b[2], what b[3], state, count, pos, flags b[10] */
#define KV_SET_TEXT 0x22u      /* window, id b[2], offset, length */
#define KV_ROWS_COMMAND 0x24u  /* window, id b[2], rows b[3], first, offset, length */
#define KV_RESULT 0x80u        /* id, original operation b[2], status b[3], value */
#define KV_CLOSE_REQUEST 0x81u /* id */
#define KV_MOVED 0x82u         /* id, x, y */
#define KV_FOCUS 0x83u         /* id, active b[2] */
#define KV_SIZE 0x93u          /* id, width, height, mode b[6] */
#define KV_WIDGET 0x90u        /* window, id b[2], reason b[3], value, second value */
#define KV_KEY 0x91u           /* window, id b[2], keys b[3], up to four keys */
#define KV_NEED_ROWS 0x92u     /* window, id b[2], rows b[3], first */
#define KV_INPUT_LOST 0x95u    /* window */

/** Status of a window command. */
#define KV_OK 0
#define KV_BAD 1       /* wrong number, size, title or flag */
#define KV_UNKNOWN 2   /* no such window */
#define KV_DUPLICATE 3 /* the number is in use */
#define KV_NO_ROOM 4   /* this program, or the desktop, has no more room */
#define KV_UNSUPPORTED 5 /* this desktop does not know the operation or widget */

#define KV_WINDOWS_EACH 4u
#define KV_WINDOWS_ALL 8u
#define KV_TITLE_MAX 63u
#define KV_MIN_WIDTH 80u
#define KV_MIN_HEIGHT 32u

/* --- Widgets --------------------------------------------------------- */

/** One widget. A block for kv_widgets is up to KV_WIDGETS_EACH records, then
 * their texts. text counts from the first byte after the records, which is
 * unused so that zero means none. Texts are CP850, end with a zero byte and
 * stand in the order of their records. */
struct kv_widget {
	uint8_t id;     /* 1 to 255 and unique, or 0 for one that never changes */
	uint8_t kind;   /* KV_PANEL ... */
	uint8_t parent; /* index of an earlier record, KV_ROOT for the window */
	uint8_t flags;  /* KV_VISIBLE ... */
	int16_t x, y, w, h; /* inside the parent, x and w even, see KV_RIGHT */
	uint16_t state, text, count, pos;
};
#define KV_WIDGETS_EACH 40u
#define KV_BLOCK_BYTES (KV_SLOT_BYTES - KV_TEXT) /* 800 */
#define KV_ROOT 0xFFu

/** Places that follow the size of the window. x = KV_RIGHT(72) begins 72
 * pixels before the right edge of the parent, w = KV_RIGHT(0) reaches it.
 * KV_BOTTOM does the same for y and h. */
#define KV_RIGHT(n) (-(int16_t)(n))
#define KV_BOTTOM(n) (-(int16_t)(n))

/** kind, and the use of state, count and pos. */
#define KV_PANEL 0u  /* colours; KV_GAUGE with maximum and value */
#define KV_LABEL 1u  /* colours and alignment; greatest length or 0; - */
#define KV_BUTTON 3u /* -; greatest length or 0; - */
#define KV_LIST 8u   /* selected row or KV_NO_ROW; rows; first visible row */

#define KV_VISIBLE 0x01u
#define KV_ENABLED 0x02u
#define KV_FOCUSED 0x04u
#define KV_DEFAULT 0x08u
#define KV_BORDER 0x20u
#define KV_SMALL 0x40u
#define KV_ACCENT 0x80u

#define KV_GAUGE 1u     /* state of a panel */
#define KV_CENTRE 1u    /* state of a label */
#define KV_ALIGN_RIGHT 2u
#define KV_NO_ROW 0xFFFFu
/** Colours for state. Both zero means black on white. 0 to 3 are black, dark
 * and light grey, white. 4 is red, 5 blue, for a light ground. 6 is light
 * blue, 7 light orange, for a dark ground. */
#define KV_COLOURS(text, ground) ((uint16_t)(((text) << 4 | (ground)) << 8))

/** what: the fields that KV_UPDATE changes. */
#define KV_STATE 0x01u
#define KV_COUNT 0x02u
#define KV_POS 0x04u
#define KV_FLAGS 0x08u
#define KV_FORGET 0x10u /* all rows of a list have new contents */

/** Reasons of KV_WIDGET. */
#define KV_PRESSED 1u /* a button */
#define KV_CHANGED 2u /* value is the new selected row */
#define KV_OPENED 3u  /* value is the row: double click or Enter */
#define KV_RIGHT_CLICK 8u /* second value is the row */

#if defined(__SDCC)
_Static_assert(sizeof(struct kv_widget) == 20u, "widget record");
#endif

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

/** Flags of kv_create_flags. Without any the window keeps its size. */
#define KV_MAXIMIZED 1u /* opens over the whole desktop, without a frame */
#define KV_SIZABLE 2u   /* the user can maximize, restore and size it */

/** Mode of KV_SIZE. The size is that inside the frame. The event comes after
 * a window is shown and after every change. Only the latest size is sent. */
#define KV_NORMAL 0u
#define KV_FULL_SIZE 1u
#define KV_MINIMIZED 2u

/** Create a hidden window without a title. It opens maximized, and the user
 * can change its size: place the widgets with KV_RIGHT and KV_BOTTOM. The
 * rectangle is the outer frame after Restore: width even from KV_MIN_WIDTH,
 * height from KV_MIN_HEIGHT, both at most the free desktop. Choose a number
 * from 1 to 65535 and do not use it again for a later window. A window off
 * the desktop is moved onto it and KV_MOVED tells where. All calls here
 * return KV_OK, another positive status, or a negative error as for
 * kv_call. */
int kv_create(uint16_t id, uint16_t x, uint16_t y, uint16_t width, uint16_t height);
/** The same with your own flags. 0 suits a small tool of fixed size. */
int kv_create_flags(uint16_t id, uint16_t x, uint16_t y, uint16_t width, uint16_t height,
		    uint8_t flags);
/** Set the title, at most KV_TITLE_MAX characters of CP850. A longer one is
 * KV_BAD. */
int kv_title(uint16_t id, const char *title);
/** Show a window, or bring a visible one to the front. It gets the focus. */
int kv_show(uint16_t id);
/** Destroy a window. This is also the answer that accepts KV_CLOSE_REQUEST. */
int kv_close(uint16_t id);

/** The value of the last RESULT: for KV_BAD, KV_NO_ROOM and KV_UNSUPPORTED
 * from kv_widgets the index of the record that was refused. */
extern uint16_t kv_value;

/** Replace all widgets of a window by a block of records and texts, at most
 * KV_BLOCK_BYTES. The desktop keeps its own copy. Nothing changes if any
 * part is refused. Zero records remove all. */
int kv_widgets(uint16_t window, const void *block, uint16_t length, uint8_t records);
/** Change the fields named in what. The others of value are ignored. */
int kv_update(uint16_t window, uint8_t id, uint8_t what, const struct kv_widget *value);
/** Replace a text, at most as long as the count of its record. */
int kv_text(uint16_t window, uint8_t id, const char *text);
/** Hand over rows of a list, usually after KV_NEED_ROWS. Each row is a byte
 * with its length, at most 128, then its characters. Send more than
 * KV_BLOCK_BYTES in several calls. */
int kv_rows(uint16_t window, uint8_t id, uint16_t first, uint8_t rows,
	    const void *bytes, uint16_t length);

#endif
