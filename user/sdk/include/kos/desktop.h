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
#define KV_BUSY 0x14u          /* id, on b[2] */
#define KV_SET_WIDGETS 0x20u   /* window, offset, length, records b[6] */
#define KV_UPDATE 0x21u        /* window, id b[2], what b[3], state, count, pos, flags b[10] */
#define KV_SET_TEXT 0x22u      /* window, id b[2], offset, length */
#define KV_GET_TEXT 0x23u      /* window, id b[2], offset, room; value is the length */
#define KV_ROWS_COMMAND 0x24u  /* window, id b[2], rows b[3], first, offset, length */
#define KV_CURSOR 0x25u        /* window, id b[2], show b[3], column, line */
#define KV_EDIT_LINE 0x26u     /* window, id b[2], room b[3], column, line, length, keys b[10] */
#define KV_SET_MENU 0x28u      /* window, offset, length */
#define KV_SET_ITEM 0x29u      /* window, command, flags b[4] */
#define KV_START 0x2Au         /* offset, length */
#define KV_RESULT 0x80u        /* id, original operation b[2], status b[3], value */
#define KV_CLOSE_REQUEST 0x81u /* id */
#define KV_MOVED 0x82u         /* id, x, y */
#define KV_FOCUS 0x83u         /* id, active b[2] */
#define KV_SIZE 0x93u          /* id, width, height, mode b[6] */
#define KV_WIDGET 0x90u        /* window, id b[2], reason b[3], value, second value */
#define KV_KEY 0x91u           /* window, id b[2], keys b[3], up to four keys */
#define KV_NEED_ROWS 0x92u     /* window, id b[2], rows b[3], first */
#define KV_MENU 0x94u          /* window, command */
#define KV_OPEN 0x96u          /* length, KV_OPEN_START b[2], args b[3]: see kv_start_as */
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
#define KV_TABS 2u   /* active tab; tabs, at most 16; -. 13 high */
#define KV_BUTTON 3u /* -; greatest length or 0; - */
#define KV_TOGGLE 4u /* KV_ON, and a group from 1 to 127 for radio buttons; -; - */
#define KV_INPUT 5u  /* first visible character, KV_SELECTED; greatest length; caret */
#define KV_CYCLE 6u  /* -; items, at most 20; selected item. 12 high */
#define KV_SCROLLBAR 7u /* KV_SLIDER; range; value. text is the size of a page */
#define KV_LIST 8u   /* selected row or KV_NO_ROW; rows; first visible row */
#define KV_GRID 9u   /* column of the cursor or KV_NO_ROW; lines; first visible line.
		      * text is the line of the cursor */
#define KV_MATRIX 10u /* colours; KV_CELLS(columns, rows); selected cell or KV_NO_ROW */
#define KV_IMAGE 11u /* KV_DEEP; rows; first visible row */
/* Tabs, cycles and matrices have several texts, one directly after the other.
 * A matrix goes line by line, with at most 256 cells.
 *
 * A bar lies across if it is wider than high, a slider always does. The value
 * goes from 0 to the range less a page, that of a slider to the range. kv_update
 * with KV_STATE changes the size of a page.
 *
 * A row of a grid is for kv_rows the number of its characters, then for each
 * the character and its colours: 0, or KV_COLOURS >> 8. A row of an image is
 * the number of its bytes, at most 254, then pixels from the left: four in a
 * byte of colours 0 to 3, or two of colours 0 to 14 with KV_DEEP. */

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
#define KV_ON 0x80u     /* state of a toggle */
#define KV_SLIDER 1u    /* state of a scrollbar */
#define KV_DEEP 1u      /* state of an image */
#define KV_CELLS(columns, rows) ((uint16_t)((columns) | (rows) << 8))
#define KV_SELECTED 0x8000u /* state of an input: the next letter replaces all */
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
/** With KV_COUNT, for a grid: lines came or went. pos is the old number of the
 * first line behind them. It and all after it keep their contents, the new ones
 * are sent next. */
#define KV_MOVE 0x20u

/** Reasons of KV_WIDGET. */
#define KV_PRESSED 1u /* a button, or value is the cell of a matrix */
#define KV_CHANGED 2u /* value is the new row, tab, item, cell or position, KV_ON or 0,
		       * or the length of an input */
#define KV_OPENED 3u  /* value is the row: double click or Enter */
#define KV_LEFT 4u    /* an input has lost the focus */
#define KV_DOWN 5u    /* a grid: values are column and line under the mouse,
		       * also for KV_OPENED and KV_RIGHT_CLICK */
#define KV_DRAG 6u    /* the same while the button is held */
#define KV_UP 7u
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
#define KV_DIALOG 4u    /* thick frame, no boxes, Escape presses KV_CANCEL */
#define KV_MODAL 8u     /* your other windows wait until this one is closed */
/** As x and y: in the middle of the program's front window. */
#define KV_CENTRED 0xFFFFu
/** Numbers of windows from here on belong to the library. */
#define KV_WINDOW_LIBRARY 0xFF00u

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
/** The pointer is an hourglass from now on, or the arrow again. For work of
 * about two seconds that leaves events waiting. It ends by itself after ten
 * seconds. Longer work should rather say in the window what it does. An older
 * desktop answers KV_UNSUPPORTED, which needs no handling. */
int kv_busy(uint16_t id, uint8_t on);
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

/** Set the cursor of a grid, column KV_NO_ROW for none. It shows while the grid
 * has the focus. show scrolls until it is visible. A grid with the focus hands
 * every key to the program as KV_KEY. */
int kv_cursor(uint16_t window, uint8_t id, uint8_t show, uint16_t column, uint16_t line);

/** Show a line of a grid and the cursor in it with one command, as kv_rows and
 * kv_cursor do. row is the number of its characters, then each with its
 * colours.
 *
 * With room the grid also shows letters before your program has them: that
 * many more, at the cursor, as if they were inserted there. Each still
 * comes as KV_KEY. Call this after all changes for the keys that you have read,
 * and it corrects what was shown. Give zero if a letter would do anything
 * else, as with a selection, or if the text has no room. Any other key and any
 * other event end it until the next call. KV_UNSUPPORTED from an older desktop:
 * use kv_rows and kv_cursor there. */
int kv_line(uint16_t window, uint8_t id, uint8_t room, uint16_t column, uint16_t line,
	    const void *row);

/** Read an input. Copies at most room - 1 characters and a zero byte. */
int kv_get_text(uint16_t window, uint8_t id, char *text, uint16_t room);

/* --- Menus ----------------------------------------------------------- */

/** Menus of a window, shown in the bar while it is in front. A block, up to
 * KV_BLOCK_BYTES, is their number, then for each menu its title, the number
 * of its lines, and the lines. Write it as one string:
 *
 *	static const char menus[] = "\1"
 *		"File\0" "\3"
 *		KV_ITEM("\1\0", "\0", KV_CTRL("\17"), "Open...")
 *		KV_LINE
 *		KV_ITEM("\2\0", "\0", KV_CTRL("\21"), "Quit");
 *	kv_menu(WINDOW, menus, sizeof menus - 1);
 *
 * The numbers are octal: a command as two bytes, low byte first, from 1 to
 * EFFFh, then flags, then a shortcut, "\0\0" for none. KView writes its
 * name. A choice arrives as KV_MENU. Length zero removes the menus. */
#define KV_ITEM(command, flags, key, text) command flags key text "\0"
#define KV_CTRL(letter) letter "\0"
#define KV_LINE "\0\0"
#define KV_NO_KEY "\0\0"
#define KV_GRAY 1u   /* flags */
#define KV_MARKED 2u
#define KV_MENUS_EACH 6u
#define KV_ITEMS_EACH 16u
#define KV_MENU_TITLE_MAX 16u
#define KV_ITEM_MAX 32u
#define KV_COMMANDS_END 0xF000u
int kv_menu(uint16_t window, const void *block, uint16_t length);
/** Set the flags of one item. */
int kv_item(uint16_t window, uint16_t command, uint8_t flags);

/* --- Programs -------------------------------------------------------- */

/** Let the desktop start an EXE or APP by its complete path. The folder of
 * the file becomes the current one. args may be empty, at most 123
 * characters. The answer comes before the start: if that fails, the user
 * gets a message. A program that needs the whole screen takes it, and calls
 * here then wait until it has ended.
 *
 * KV_OPEN goes only to the desktop's own file browser. It reads the folder
 * that the user wants to see with kv_get_text(0, 0, ...). */
int kv_start(const char *path, const char *args);

/** For the file browser, which looks into the file: how to run it, and the
 * range of an APP, zero for a whole file. KV_OPEN with KV_OPEN_START in b[2]
 * asks it for that about the program named by the text. Its answer has
 * KV_AS_ANSWER, and empty args keep those of the question. */
#define KV_AS_WHOLE 0u    /* with the whole display */
#define KV_AS_BESIDE 1u   /* beside the desktop */
#define KV_AS_SCREEN 2u   /* below the menu bar, then back to the desktop */
#define KV_AS_COMMAND 3u  /* the same in the shell, which stays */
#define KV_AS_ALONE 4u    /* the others stand still */
#define KV_AS_HIDDEN 5u   /* beside the desktop, and it has no windows */
#define KV_AS_ANSWER 0x80u
#define KV_OPEN_START 1u  /* and in b[3]: the question has args */
struct kv_start_as {
	uint8_t how;
	uint32_t base, length;
};
int kv_start_as(const char *path, const char *args, const struct kv_start_as *as);

/* --- Dialogs --------------------------------------------------------- */

/** These open a window, wait for the answer and close it. Your other windows
 * cannot be used meanwhile. Their events, such as KV_NEED_ROWS, go to
 * kv_others if you have set it. It may answer them, but not open a dialog.
 * All return a negative error if the window cannot be opened or the desktop
 * has gone. The numbers are also those of the buttons. */
#define KV_ACCEPT 1
#define KV_CANCEL 2
#define KV_DECLINE 3
extern void (*kv_others)(const struct kv_packet *event);

/** Up to four lines, separated by \n, of at most 40 characters. A null
 * decline or cancel leaves that button out. Returns the button. */
int kv_alert(const char *title, const char *text, const char *accept,
	     const char *decline, const char *cancel);
/** Let the user edit text, at most most characters, 1 to 200. It needs one
 * byte more. It changes only if the result is KV_ACCEPT. */
int kv_prompt(const char *title, const char *label, char *text, uint8_t most);
/** Choose one of up to 255 rows. Returns its index, or KV_NO_CHOICE. */
#define KV_NO_CHOICE 256
int kv_choice(const char *title, const char *const *rows, uint8_t count, uint8_t selected);
/** Let the user choose an existing file, a name for saving, or a folder.
 * path has room for KOS_PATH_MAX characters. It holds the proposal, a file or
 * a folder or nothing, and after KV_ACCEPT the complete path. A file to be
 * replaced has already been confirmed. filter is a list of endings such as
 * "MOD DEF", or null for all files. memory, at least 256 bytes, is used only
 * during the call. It decides how many names are listed, about 70 in 1 KB.
 * Others can still be typed. */
#define KV_FILE_OPEN 0u
#define KV_FILE_SAVE 1u
#define KV_FILE_FOLDER 2u
int kv_file(uint8_t mode, const char *filter, char *path, void *memory, uint16_t bytes);
/** Show progress up to most while you work. Call kv_progress often: it
 * changes value and text, handles waiting events and returns KV_CANCEL once
 * the user has asked for it, else zero. */
int kv_progress_open(const char *title, uint16_t most);
int kv_progress(uint16_t value, const char *text);
void kv_progress_close(void);

#endif
