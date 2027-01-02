/** Shared by place.c, widgets.c and lists.c only. */
#ifndef KDESK_WIDGETS_H
#define KDESK_WIDGETS_H
#include "desk.h"

#define LIST(k) ((struct list_state *)((uint8_t *)records+PAGE_LISTS)+(k))

/** The widget that aim has chosen in the mapped page. */
extern struct place here;
extern const struct kv_widget *what;
extern uint8_t which,window_of;
extern struct list_place lp;    /* if it is a list */
extern struct list_state *ls;
/** The thumb is drawn at drag_pos while dragging is set. */
extern uint8_t dragging;
extern uint16_t drag_pos;
void aim(uint8_t i, uint8_t n);
/** Draw the chosen widget if it is one of more.c or looks.c. */
void more_look(void);
void looks(void);
/** Widgets that keys and clicks reach. */
#define USED(kind) ((1u<<(kind)) & (1u<<KV_BUTTON|1u<<KV_LIST|1u<<KV_INPUT|1u<<KV_TABS| \
                    1u<<KV_TOGGLE|1u<<KV_CYCLE|1u<<KV_SCROLLBAR|1u<<KV_GRID|1u<<KV_MATRIX))
/** Widgets whose rows come from the program. */
#define ROWED(kind) ((kind)>=KV_LIST && (kind)!=KV_MATRIX)
/** One of several texts of the chosen widget. */
const char *label(uint8_t n);
uint8_t ink(uint8_t colour);
/** The row that looks different: selected, or with the cursor. */
#define mark() (what->kind==KV_GRID ? what->text : what->state)

/* cells.c: a bar that lies across, rows of a grid and an image, a cell of a matrix. */
void draw_across(void);
void draw_matrix(void);
void grid_row(uint16_t row, uint8_t from);
void grid_cursor(void);
/** Bytes of the row that are not white on the display, the cursor included, or zero
 * if that is not known. An empty one has 1. */
extern uint8_t row_used;
/** How much of the rows a picture must contain to move them, before they change.
 * The widget had this many. */
extern int wide;
void measure_rows(uint16_t count);
uint8_t cursor_shows(void);
void image_rows(void);
/** Measures of a matrix. */
extern struct cells { uint8_t cols,rows,w,h; } cells;
void measure_cells(void);
void invert_cell(uint16_t n);
/* echo.c, for lists.c and line.c. */
extern uint8_t echo_window,echo_record,echo_id,echo_owed,echo_key;
/* update.c: copy the record of this id. Return its index or NONE. */
uint8_t widget_find(uint8_t i, uint8_t id, struct kv_widget *w);
/* check.c, for update.c as well. */
void correct(struct kv_widget *w);
/** State of a field beside KV_SELECTED: only from anchor to the caret. */
#define PARTLY 0x4000u
/* update.c */
void field_ends(const struct program_window *w, struct kv_widget *r);
/** A bar that lies across. */
uint8_t across(void);

#define empty(r) ((r)->left>=(r)->right || (r)->top>=(r)->bottom)
/** a * b / c. The SDK has no 32-bit multiplication. */
uint16_t scale(uint16_t a, uint16_t b, uint16_t c);
/** The window of the widget is the front one. */
uint8_t in_front(void);
uint8_t *row_at(const struct list_state *s, uint16_t row);
/** Track of a scrollbar, and the thumb for a first row, from left to right if
 * it lies across. */
struct track { int top,bottom,thumb,size; uint16_t most; };
extern struct track track;
/** Greatest first visible row. */
uint16_t last_top(void);
void measure_track(uint16_t pos);

/** Draw a part of the chosen widget where no other window covers it. */
enum { PART_WIDGET, PART_AREA, PART_ROWS, PART_BAR, PART_PRESS, PART_CURSOR, PART_CELL };
extern uint16_t part_cell;
void show(uint8_t kind);
void show_rows(uint8_t first, uint8_t end, uint8_t from);
/** One row of the data, from this character on, if it is visible. */
void show_row(uint16_t row, uint8_t from);
#endif
