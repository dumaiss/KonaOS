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
/** Draw the chosen widget if it is one of more.c. */
void more_look(void);
/** Widgets that keys and clicks reach. */
#define USED(kind) ((1u<<(kind)) & (1u<<KV_BUTTON|1u<<KV_LIST|1u<<KV_INPUT))

#define empty(r) ((r)->left>=(r)->right || (r)->top>=(r)->bottom)
/** a * b / c. The SDK has no 32-bit multiplication. */
uint16_t scale(uint16_t a, uint16_t b, uint16_t c);
/** The window of the widget is the front one. */
uint8_t in_front(void);
uint8_t *row_at(const struct list_state *s, uint16_t row);
/** Track of the scrollbar, and the thumb for a first row. */
struct track { int top,bottom,thumb,size; uint16_t most; };
extern struct track track;
/** Greatest first visible row. */
uint16_t last_top(void);
void measure_track(uint16_t pos);

/** Draw a part of the chosen widget where no other window covers it. */
enum { PART_WIDGET, PART_AREA, PART_ROWS, PART_BAR, PART_PRESS };
void show(uint8_t kind);
void show_rows(uint8_t first, uint8_t end, uint8_t from);
/** One row of the data, from this character on, if it is visible. */
void show_row(uint16_t row, uint8_t from);
#endif
