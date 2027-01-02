/** What the parts of the desktop share. All of it stays resident, so that
 * every overlay can use it. */
#ifndef KDESK_DESK_H
#define KDESK_DESK_H
#include "kos.h"
#include "kos/desktop.h"
#include "kos/gfx.h"
#include "kos/ui.h"
#include "link.h"

#define NONE 255u
/** Each program has one place for a dialog beside the common ones. */
#define WINDOWS (KV_WINDOWS_ALL+KV_CLIENTS)
#define TITLE_HEIGHT 12         /* with its rule, one more in a dialog */
extern const struct ui_rect desktop; /* below the menu bar */

/** One window of a connected program, beside desk.slot[i] with its place. x,
 * y and active are what the program knows. Whatever differs is sent when
 * its ring has room, so only the latest state ever travels. */
struct program_window {
    uint16_t id;
    uint8_t owner;    /* client number plus one, zero if free */
    uint8_t active, close;
    uint8_t want_rows; /* a list may have to ask for rows */
    int x,y;
    int page;         /* private page or -1, valid while records != 0 */
    uint8_t records;
    uint8_t focus;    /* record with the focus or NONE */
    uint8_t flags;    /* KV_MAXIMIZED and so on, from its creation */
    uint8_t minimized;
    uint8_t tell_size;
    uint8_t reserved; /* takes the program's place for a dialog */
    uint8_t menus;    /* in its page */
    char title[KV_TITLE_MAX+1];
};
extern struct program_window window[WINDOWS+1];
/** The menus of a text program lie in a page as those of a window. */
#define TEXT_APP WINDOWS
struct frame {
    struct ui_rect bounds,saved;
    uint8_t open,full;
};
/** order goes from back to front. The rest belongs to windows.c. */
extern struct desk {
    struct frame slot[WINDOWS];
    uint8_t order[WINDOWS],count,front,tracking,outline,clicked;
    int x,y;
    struct ui_rect pending;
    uint32_t when;
} desk;

/** Reasons that still need a turn: the KOS_EV_* and KV_* bits plus this one
 * in the place of INPUT. */
#define WORK_EVENTS KOS_EV_INPUT
extern uint8_t work;

/* --- windows.c: order and frames ------------------------------------------ */

/** Open a window or bring it to the front. */
void window_front(uint8_t id);
/** The front window goes behind the others, or away. */
void window_back(uint8_t close);
/** Window under a point or NONE. */
uint8_t window_at(int x, int y);
/** Values of desk.tracking. TITLE needs a held button, the other two end
 * with a click or Enter. */
enum { TRACK_TITLE=1, TRACK_MOVE, TRACK_SIZE };
enum { TRACK_DONE=1, TRACK_TWICE };
void track_start(uint8_t mode, const struct ui_event *e);
uint8_t track_title(const struct ui_event *e, uint32_t now);
/** Give it every event while desk.tracking is set. TRACK_DONE: the frame of
 * the front window has changed. */
uint8_t track_event(const struct ui_event *e);

/* --- menu.c: menu bar, menus and the desktop's own panel ------------------ */

#define ENTRY_TEXT 32u
#define CTRL_A 1
#define CTRL_C 3
#define CTRL_R 18
#define CTRL_V 22
#define CTRL_W 23
#define CTRL_X 24
/** Commands. Those of programs are below. */
#define DO_ABOUT 0xf001u
#define DO_QUIT 0xf002u
#define DO_RESCAN 0xf003u
#define DO_FULL 0xf004u     /* maximize or restore */
#define DO_MINIMIZE 0xf005u
#define DO_MOVE 0xf006u
#define DO_SIZE 0xf007u
#define DO_CLOSE 0xf008u
#define DO_NEXT 0xf009u
#define DO_APPS 0xf00au
#define DO_FILES 0xf00bu
#define DO_SETTINGS 0xf00cu
#define DO_WINDOW 0xf010u   /* and its index */
#define DO_START 0xf020u    /* the shell, then the programs */
#define DO_STOPS 0xf040u
#define DO_STOP 0xf041u     /* and its place in started */
#define MENU_PASS 0u
#define MENU_CONSUMED 0xffffu
/** Draw the bar. No menu is open afterwards. */
void bar_draw(void);
/** Its right end, or all of it if other menus belong there now. */
void bar_update(void);
/** The command of a shortcut in the menus of the front window, or zero. */
uint16_t menu_key(int key);
uint8_t menu_open(void);
/** A command after its menu has gone, MENU_CONSUMED, or MENU_PASS if the
 * event is for the windows. */
uint16_t menu_event(const struct ui_event *e);
/** Ignore the mouse until all buttons are up. */
extern uint8_t menu_suppress;
/** Show alert, what this is, or the question before Stop. stopping can be
 * SILENT for a text program that does not take a command. */
#define SILENT (BESIDE+2u)
/** And the question before Return to Shell. */
#define LEAVING (BESIDE+3u)
/** logo.g6 in ROM, from tools/g6pack.py. */
#define LOGO_WIDTH 56u
#define LOGO_HEIGHT 46u
void panel(void);
enum { PANEL_GONE, PANEL_STAYS, PANEL_STOP };
uint8_t panel_event(const struct ui_event *e);

/* --- pages.c: the private page of a window ----------------------------- */

/** Records and texts at 0000h, menus at 0320h, state of the lists at 0640h,
 * their rows at 0680h. */
#define PAGE_MENUS 0x0320u
#define LISTS 8u
#define PAGE_LISTS 0x0640u
#define PAGE_ROWS 0x0680u
#define ROW_BYTES (KV_PAGE_BYTES-PAGE_ROWS)
struct list_state {
    uint16_t at;       /* place of its rows in the page, zero if unused */
    uint8_t rows;      /* row r is kept in place r % rows */
    uint8_t cols;      /* characters of a row, after its length byte */
    uint8_t record;
    uint8_t asked_rows; /* rows asked for and not yet delivered */
    uint16_t asked;
};
#define MISSING 255u   /* length byte of a row that has not arrived */

/** Records of the mapped window, or of a block that is being checked. */
extern struct kv_widget *records;
/** Show the page of window i in the DATA zone. Nothing else may be shown
 * there, so unmap it before any link call. Return a negative error. */
int page_map(uint8_t i);
void page_unmap(void);
/** Give a window its page. Return a negative error. */
int page_new(uint8_t i);
void page_free(uint8_t i);

/* --- draw.c: clipped drawing in native pixels -------------------------- */

/** The first error stops all drawing until it is taken with draw_error. */
extern const struct ui_rect *clip;
/** First line of the display, zero on the desktop. A terminal scrolls. */
extern uint8_t shift;
/** Free lines of video memory. Menus and panels save at most 199 lines from
 * 256, the pointer owns those from 496. */
#define STRIP 464
int draw_error(void);
/** Colours 0 to 15. */
void fill(int x, int y, int w, int h, uint8_t colour);
/** Exchange each colour with the one that differs by these bits. */
void flip(int x, int y, int w, int h, uint8_t colour);
/** Invert colours 0 to 3. */
void invert(int x, int y, int w, int h);
void frame(int x, int y, int w, int h, uint8_t side, uint8_t colour);
/** x is even. Only the part inside clip appears. Follow the mouse after
 * every line or so. */
void text(int x, int y, const char *s, uint8_t n, uint8_t fg, uint8_t bg, uint8_t font);
void copy(int from_x, int from_y, int x, int y, int w, int h);
int char_width(uint8_t font);
/** Between the screen and the lines beside it, without clip. */
void copy_raw(int from_x, int from_y, int x, int y, int w, int h);
/** The parts of a that b leaves, up to four. */
uint8_t exposed(struct ui_rect *out, const struct ui_rect *a, const struct ui_rect *b);

/** Move the pointer during long work. Nothing gets lost: desk_wait reports
 * the clicks later. */
void follow(void);

/* --- scene.c: windows ---------------------------------------------------- */

/** Prepare the video memory of a new session. */
int scene_init(void);
void scene_pointer(uint8_t busy);
/** Draw everything below the menu bar. */
void scene_draw(void);
/** Draw one rectangle again, whatever covers it. */
void scene_damage(const struct ui_rect *r);
void scene_title(uint8_t i);
/** Copy the front window from its old place and repair what it left. */
void scene_move(const struct ui_rect *old);
/** Icon under a point of the background, or NONE. */
#define ICONS 2u
uint8_t scene_icon(int x, int y);
/** The front window has another size than here. */
void scene_size(const struct ui_rect *old);
/** Maximize or restore the front window. */
void scene_full(void);
/** The bar is out of date: 1 maybe, 2 certainly. */
extern uint8_t bar_stale;
/** Bring window i to the front, and above it a modal one of its program.
 * Draw as little as possible. */
void scene_raise(uint8_t i);
/** Send the front window back, or take it away. */
void scene_back(uint8_t close);

/* --- widgets.c: drawing and moving widgets ------------------------------- */

/** Rectangle on the screen, and what its parents leave visible of it. */
struct place {
    struct ui_rect r,seen;
};
/** What a window has inside its frame, now or with its largest size. */
void window_inside(uint8_t i, uint8_t largest, struct ui_rect *r);
/** Place of the contents of window i. Calculate again after moving. */
void widget_root(uint8_t i, uint8_t largest);
void widget_place(uint8_t n, struct place *p);
/** Measures of a list. */
struct list_place {
    struct ui_rect r;   /* rows, without frame and scrollbar */
    int text;           /* left edge of the text */
    uint8_t height,font;
    uint8_t whole,rows; /* rows visible completely, or at least in part */
    uint8_t cols;
};
void list_measure(uint8_t n, const struct ui_rect *r, struct list_place *l);

/** Draw all widgets of the mapped window inside clip. */
void widget_all(uint8_t i);
/** The following map the page themselves and respect covering windows. */
void widget_draw(uint8_t i, uint8_t n);      /* one widget */
void widget_area(uint8_t i, uint8_t n);      /* everything in its place */
void widget_active(uint8_t i);               /* after a change of depth */
/** Record under a point: a button or list that can be used, or NONE. */
uint8_t widget_hit(uint8_t i, int x, int y);
/** Move the focus. NONE takes it away. */
void widget_focus(uint8_t i, uint8_t n);
uint8_t widget_next(uint8_t i, uint8_t n);   /* for Tab */
uint8_t widget_default(uint8_t i);

/** The button that looks pressed. */
extern uint8_t pressed_window,pressed;
void widget_press(uint8_t i, uint8_t n, uint8_t down);

/* --- more.c and use.c: use of the other widgets --------------------------- */

/** Return zero if the widget has no use for the key. */
uint8_t more_key(uint8_t i, uint8_t n, int key);
/** drag: the button has been held since a press, select up to here. */
void more_press(uint8_t i, uint8_t n, int x, int y, uint8_t drag);
/** Page of the clipboard or negative. */
extern int clip_page;
/** The same for all but fields. */
uint8_t use_key(uint8_t i, uint8_t n, int key);
void use_press(uint8_t i, uint8_t n, int x, int y);
/** This item of a cycle has been chosen. */
void use_item(uint8_t i, uint8_t n, uint8_t item);
/** Open the items of a cycle as a menu. popup_due holds the window plus one
 * until the loop can do it. */
extern uint8_t popup_due,popup_widget;
/** As popup_due: a menu at the pointer, and popup_widget says which. */
#define POPUP_POINTER 254u
enum { POPUP_CUP, POPUP_PROGRAM, POPUP_WINDOW, POPUP_FIELD };
void menu_popup(void);

/** Select a row, or KV_NO_ROW. show scrolls until it is visible. Return one
 * if the selection has changed. */
uint8_t list_select(uint8_t i, uint8_t n, uint16_t row, uint8_t show);
/** The first visible row, or the value of a scrollbar, becomes pos or the
 * nearest one possible. Return one if it has changed. */
uint8_t list_scroll(uint8_t i, uint8_t n, int32_t pos);
/** Move the cursor of a grid. show scrolls until it is visible. */
void grid_move(uint8_t i, uint8_t n, uint16_t column, uint16_t line, uint8_t show);
void list_forget(uint8_t i, uint8_t n, uint16_t from);
/** The lines of a grid from first on have moved by the change of its count. */
void list_shift(uint8_t i, uint8_t n, uint16_t first, uint16_t old);
/** The window has another size. Fill the lists up to their ends. */
void list_resized(uint8_t i);
/** Rows in block: length byte and characters. */
uint8_t list_rows(uint8_t i, uint8_t n, uint16_t first, uint8_t rows, uint16_t length);
/** The next request for rows of window i. Return zero if there is none. The
 * request counts as sent only after list_asked. */
uint8_t list_need(uint8_t i, uint8_t *id, uint16_t *first);
void list_asked(void);
/** Return one if a list has the focus of window i, two while it lacks rows. */
uint8_t list_waits(uint8_t i);

/** Parts of a list under the pointer. */
enum { LIST_NOTHING, LIST_ROW, LIST_UP, LIST_DOWN, LIST_ABOVE, LIST_BELOW, LIST_THUMB, LIST_CELLS,
       LIST_FIELD };
struct list_hit {
    uint8_t part;
    uint16_t whole; /* rows of a page */
    uint16_t row,column; /* of LIST_ROW. LIST_CELLS: the nearest of a grid */
    uint16_t pos,count,selected;
    int grab;       /* pointer below the top of the thumb */
};
void list_hit(uint8_t i, uint8_t n, int x, int y, struct list_hit *h);
/** The same, always as a place in the grid. It may be a line above or below. */
void grid_hit(uint8_t i, uint8_t n, int x, int y, struct list_hit *h);
/** Show the thumb elsewhere while it is dragged. Return its position. */
uint16_t list_drag(uint8_t i, uint8_t n, int x, int y, int grab);

/* --- check.c and update.c -------------------------------------------------------------- */

/** One copy of what a program has sent, so it cannot change any more. */
extern uint8_t block[KV_BLOCK_BYTES];
extern uint16_t result_value;
uint8_t check_widgets(uint8_t i, uint16_t length, uint8_t count);
uint8_t check_update(uint8_t i, const struct kv_packet *p);
uint8_t check_text(uint8_t i, uint8_t id, uint16_t length);
uint8_t check_cursor(uint8_t i, const struct kv_packet *p);
uint8_t check_line(uint8_t i, const struct kv_packet *p);
uint8_t check_rows(uint8_t i, uint8_t id, uint8_t rows, uint16_t first, uint16_t length);
uint8_t check_menus(uint8_t i, uint16_t length);
uint8_t check_item(uint8_t i, uint16_t command, uint8_t flags);
/** Copy the text of a field to block. Return NONE or its status. */
uint8_t check_field(uint8_t i, uint8_t id, uint16_t *length);
/** Take over the block that check_widgets has accepted. */
uint8_t widgets_set(uint8_t i, uint16_t length, uint8_t count);

/* --- input.c -------------------------------------------------------------- */

/** Ticks until the held button acts again, or KOS_FOREVER. */
extern uint16_t input_delay;
extern uint8_t input_held;
void input_press(uint8_t i, const struct ui_event *e);
void input_drag(const struct ui_event *e);
void input_repeat(void);
void input_wheel(uint8_t i, const struct ui_event *e);
void input_key(uint8_t i, int key);
/** Ctrl+A, C, X and V of the field with the focus. They come before the
 * shortcuts of the menus. Return zero if there is no field. */
uint8_t input_clip(uint8_t i, int key);
/** The next key, zero, or a negative error. A held key can be faster than the
 * picture. In a list, what has come of an arrow since then is one event,
 * which input_key handles as a whole. keys_wait: some are still to come. */
int input_next(void);
extern uint8_t keys_wait;
/** The window has new widgets or is gone. */
void input_drop(uint8_t i);

/* --- echo.c --------------------------------------------------------------- */

/** Show a letter at the cursor of a grid at once, then note it for the program.
 * Return zero if the program did not allow it here, and nothing is done. It is no
 * shortcut of a menu then. echo_room counts the letters that are allowed. */
uint8_t echo(int key);
extern uint8_t echo_room;
/** Keys on the display that wait for a pause, or for the next other event. A
 * program at work would keep the desktop from the next key for 19 ms. */
extern uint8_t echo_hold;
#define ECHO_PAUSE 24u /* ticks of 6.4 ms */
#define ECHO_MOST 8u   /* keys */
/** The cursor may be elsewhere for the next key. */
void echo_stop(void);

/* --- clients.c ------------------------------------------------------------ */

/** Handle all noted work once. No menu, drag or panel may be open. */
void clients_turn(void);
/** Note the event of a widget for the program. Return zero if it got lost. */
uint8_t client_note(uint8_t i, uint8_t op, uint8_t id, uint8_t reason, uint16_t a, uint16_t b);
/** Keys noted for each program, as it counts those that it has read. */
extern uint8_t keyed[KV_CLIENTS];
/** Forget the notes of a window. */
void client_forget(uint8_t i);

/* --- terminal.c: text programs below the bar ------------------------------ */

/** The bar belongs to a text program. */
extern uint8_t terminal;
#define DO_LEAVE 0xf00du    /* Quit in its menu */
#define DO_PASTE 0xf00fu
/** Run what launch has noted until it ends. */
void terminal_run(int keys);
/** Start it with keyboard and display on loan. */
int launch_text(struct kos_pid *id);
void launch_ended(int rc, uint16_t status);
/** What the bar calls it. */
extern char text_name[16];
/** The noted program is a text program that knows the bar. */
uint8_t launch_below(void);

/* --- copy.c: the text on the display of a terminal ------------------------- */

/** Handle an event in the text of a program that does not use the mouse. Return
 * one if it belongs to a selection. selecting: the button is still held. */
uint8_t text_select(void);
extern uint8_t selecting;
/** Type the clipboard for the program in front. paste_more returns the ticks
 * until the next piece, or KOS_FOREVER after the last one. */
void paste_begin(void);
uint16_t paste_more(int keys);
/** Keep the text while a program has the whole display. text_restore returns
 * one if it is there again. Both need the display for themselves. */
void text_save(void);
uint8_t text_restore(void);
void text_drop(void);

/* --- launch.c ------------------------------------------------------------- */

#define PROGRAMS 16u
enum { LAUNCH=300 };
#define FOLDER "/fs/apps"
#define APP_NAME 32u /* width of the name in APPINFO */
/** Programs of the menu: the file, and the name that is shown. programs.c */
struct program {
    char file[14];
    char name[APP_NAME+1];
};
extern struct program program[PROGRAMS];
extern uint8_t programs;
/** Find the files. Their names take longer, so the desktop asks for one after
 * the other when there is nothing else to do. unnamed counts what is left. */
void launch_scan(void);
extern uint8_t unnamed;
void launch_name(void);
/** Start the shell, which returns LAUNCH, or have the browser look at a program
 * of the menu, which returns zero. */
int launch(uint8_t n);
/** Note the request of a program in block: path and arguments, each with its
 * zero, and from the browser a struct kv_start_as. Return its status. */
uint8_t launch_request(uint16_t length);
extern uint8_t launch_due;
/** Start what the browser has looked at. LAUNCH if it needs the screen. */
int launch_go(void);
/** The file browser runs all the time. Start it, or let it show a folder. */
void browser_start(void);
void browser_open(uint8_t n);
/** What it still has to be told about, or an empty text. due is 1 for a folder
 * to show, 2 for a program, and 3 if that has arguments. */
extern char folder[KOS_PATH_MAX];
extern uint8_t folder_due;
/** Programs that KView started and must collect. The file browser has the
 * last place, so that all others stay for programs. A free place has no
 * name. Any process slot is possible, also zero after an earlier desktop. */
#define BESIDE 8u
struct started {
    struct kos_pid id;
    char name[16];
};
extern struct started started[BESIDE+1];
#define browser started[BESIDE].id
/** Place plus one of the program that the panel asks about, or zero. */
extern uint8_t stopping;
/** The place plus one of the program that the hourglass waits for, or zero. It
 * ends with the first window of the program, with its end, or after a while.
 * The place of the browser means that it still looks into the file. */
extern uint8_t starting;
/** Instead of a place: a program has asked for it with KV_BUSY. */
#define BUSY 255u
void launch_busy(uint8_t on);
extern int timer;
/** Wait for this one, from now on. */
void launch_wait(uint8_t place);
void launch_since(void);
/** Back to the arrow. */
void launch_arrived(void);
/** Client n shows a window. */
void launch_shown(uint8_t n);
/** Give up on a program that shows nothing. */
void launch_tick(void);
/** The hourglass has been there for long enough. */
uint8_t launch_late(void);
/** Start Settings. If it runs already, return its window, otherwise WINDOWS. */
uint8_t launch_settings(void);
/** End it and all programs that it started, without asking them. */
void launch_stop(void);
/** Run the frozen program on the whole screen. */
void launch_run(void);
void launch_collect(void);
/** Text for the next panel, empty if there is none. */
extern char alert[64];
#endif
