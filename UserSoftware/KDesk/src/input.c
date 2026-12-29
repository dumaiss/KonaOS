/** Keys, clicks and wheel for the widgets. Nothing here waits for the
 * program: it only learns afterwards what has happened. */
#include "desk.h"
#include "kos/keyboard.h"
#include "kos/timer.h"

/** Repeat of a held arrow, in ticks of 6.4 ms. */
#define DELAY 60u
#define REPEAT 2u
#define DOUBLE 19531UL /* half a second of the timer */

uint16_t input_delay;
uint8_t input_held;     /* LIST_UP and so on, LIST_ROW for a button, or zero */
static uint8_t in,on;   /* window and record under a held button */
static int grab;
static uint16_t dragged;
static uint8_t clicked,clicked_on; /* window plus one, and record */
static uint16_t clicked_row;
static uint32_t when;
extern int timer;

static uint8_t kind(uint8_t i, uint8_t n, uint8_t *id)
{
    uint8_t k=NONE;
    if (n!=NONE && !page_map(i)) {
        k=records[n].kind;
        *id=records[n].id;
        page_unmap();
    }
    return k;
}

void input_drop(uint8_t i)
{
    if (clicked==i+1) clicked=0;
    if (pressed_window==i) pressed_window=NONE;
    if (input_held && in==i) input_held=0;
    if (!input_held) input_delay=KOS_FOREVER;
}

/** Report a selection made by the user. */
static void choose(uint8_t i, uint8_t n, uint8_t id, uint16_t row)
{
    if (list_select(i,n,row,1)) client_note(i,KV_WIDGET,id,KV_CHANGED,row,0);
}

static void step(void)
{
    struct list_hit h;
    int32_t pos;
    list_hit(in,on,0,0,&h);
    pos=h.pos;
    if (input_held==LIST_UP) --pos;
    else if (input_held==LIST_DOWN) ++pos;
    else if (input_held==LIST_ABOVE) pos-=h.whole;
    else pos+=h.whole;
    list_scroll(in,on,pos);
}

/**
 * Implementation walkthrough:
 * 1. A click selects the widget first.
 * 2. A button acts when it is released, so only its look changes.
 * 3. Arrows and track act at once, and again while they are held. A second
 *    click on the same row opens it.
 */
void input_press(uint8_t i, const struct ui_event *e)
{
    uint8_t n=widget_hit(i,e->x,e->y),id=0,k=kind(i,n,&id),twice=0;
    struct list_hit h;
    uint32_t now=0;
    if (k==NONE) return;
    /* Phase 1. */
    if (k==KV_LIST) list_hit(i,n,e->x,e->y,&h);
    if (e->pressed & MOUSE_RIGHT) {
        if (k!=KV_LIST || h.part!=LIST_ROW) return;
        widget_focus(i,n);
        choose(i,n,id,h.row);
        client_note(i,KV_WIDGET,id,KV_RIGHT_CLICK,0,h.row);
        return;
    }
    widget_focus(i,n);
    in=i;
    on=n;
    if (k!=KV_BUTTON && k!=KV_LIST) {
        more_press(i,n,e->x,e->y);
        return;
    }
    /* Phase 2. A click too short to be seen as held counts as well. */
    if (k==KV_BUTTON) {
        if (e->buttons & MOUSE_LEFT) {
            input_held=LIST_ROW;
            widget_press(i,n,1);
        } else client_note(i,KV_WIDGET,id,KV_PRESSED,0,0);
        return;
    }
    /* Phase 3. */
    if (h.part==LIST_ROW) {
        (void)timer_now(timer,&now);
        if (clicked==i+1 && clicked_on==n && clicked_row==h.row && now-when<=DOUBLE) twice=1;
        clicked=twice ? 0 : i+1;
        clicked_on=n;
        clicked_row=h.row;
        when=now;
        choose(i,n,id,h.row);
        if (twice) client_note(i,KV_WIDGET,id,KV_OPENED,h.row,0);
        return;
    }
    if (h.part==LIST_NOTHING) return;
    input_held=h.part;
    if (h.part==LIST_THUMB) {
        grab=h.grab;
        dragged=h.pos;
    } else {
        step();
        input_delay=DELAY;
    }
    if (!(e->buttons & MOUSE_LEFT)) {
        input_held=0;
        input_delay=KOS_FOREVER;
    }
}

void input_repeat(void)
{
    if (!input_held || input_delay==KOS_FOREVER) return;
    step();
    input_delay=REPEAT;
}

/** A button is held. Leaving it cancels, coming back presses it again. */
void input_drag(const struct ui_event *e)
{
    uint8_t held=input_held,id=0,over;
    uint8_t cancel=!e->present || e->key==KEY_ESC || (e->pressed & MOUSE_RIGHT);
    uint8_t up=cancel || !(e->buttons & MOUSE_LEFT);
    if (held==LIST_THUMB) {
        if (!cancel) dragged=list_drag(in,on,e->y-grab);
        if (up) {
            struct list_hit h;
            list_hit(in,on,0,0,&h);
            input_held=0;
            if (cancel || dragged==h.pos) (void)widget_active(in);
            else list_scroll(in,on,dragged);
        }
        return;
    }
    if (held==LIST_ROW) {
        over=!cancel && widget_hit(in,e->x,e->y)==on;
        widget_press(in,on,over && !up);
        if (up && over && kind(in,on,&id)==KV_BUTTON)
            client_note(in,KV_WIDGET,id,KV_PRESSED,0,0);
    }
    if (up) {
        input_held=0;
        input_delay=KOS_FOREVER;
    }
}

void input_wheel(uint8_t i, const struct ui_event *e)
{
    uint8_t n=widget_hit(i,e->x,e->y),id;
    struct list_hit h;
    if (kind(i,n,&id)!=KV_LIST) return;
    list_hit(i,n,e->x,e->y,&h);
    list_scroll(i,n,(int32_t)h.pos-(e->wheel+(e->wheel<<1)));
}

/** Show a key press on a button for a moment. */
static void press(uint8_t i, uint8_t n)
{
    uint8_t id=0;
    if (kind(i,n,&id)!=KV_BUTTON) return;
    widget_press(i,n,1);
    (void)kos_wait_any(0,0,8u,0);
    widget_press(i,n,0);
    client_note(i,KV_WIDGET,id,KV_PRESSED,0,0);
}

/** The button for Escape: Cancel, or No, or the only one. */
static uint8_t escape(uint8_t i)
{
    uint8_t n,best=NONE,rank=0,k;
    if (page_map(i)) return NONE;
    for (n=0; n<window[i].records; ++n) {
        if (records[n].kind!=KV_BUTTON || !(records[n].flags & KV_ENABLED)) continue;
        k=records[n].id==KV_CANCEL ? 3 : records[n].id==KV_DECLINE ? 2 : 1;
        if (k>rank) {
            rank=k;
            best=n;
        } else if (k==1 && rank==1) best=NONE;
    }
    page_unmap();
    return best;
}

static uint8_t list_key(uint8_t i, uint8_t n, uint8_t id, int key)
{
    struct list_hit h;
    int32_t row;
    list_hit(i,n,0,0,&h);
    row=h.selected;
    if (key=='\r') {
        if (h.selected==KV_NO_ROW) return 0;
        client_note(i,KV_WIDGET,id,KV_OPENED,h.selected,0);
        return 1;
    }
    switch (key) {
    case KEY_UP: --row; break;
    case KEY_DOWN: ++row; break;
    case KEY_PGUP: row-=h.whole; break;
    case KEY_PGDN: row+=h.whole; break;
    case KEY_HOME: row=0; break;
    case KEY_END: row=h.count; break;
    default: return 0;
    }
    if (!h.count) return 1;
    if (h.selected==KV_NO_ROW && key!=KEY_HOME && key!=KEY_END) row=h.pos;
    if (row<0) row=0;
    if (row>=h.count) row=h.count-1;
    choose(i,n,id,row);
    return 1;
}

/** The widget with the focus comes first, then Tab and Enter for the whole
 * window, then the program. */
void input_key(uint8_t i, int key)
{
    uint8_t n=window[i].focus,id=0,k=kind(i,n,&id);
    clicked=0;
    if (k==KV_LIST && list_key(i,n,id,key)) return;
    if (k==KV_BUTTON && (key=='\r' || key==' ')) {
        press(i,n);
        return;
    }
    if (k!=KV_BUTTON && k!=KV_LIST && k!=NONE && more_key(i,n,key)) return;
    if (key=='\t' && window[i].records) {
        n=widget_next(i,n);
        if (n!=NONE) {
            widget_focus(i,n);
            return;
        }
    }
    if (key=='\r') {
        n=widget_default(i);
        if (n!=NONE) {
            press(i,n);
            return;
        }
        if (k==KV_INPUT) {
            client_note(i,KV_WIDGET,id,KV_OPENED,0,0);
            return;
        }
    }
    if (key==KEY_ESC && (window[i].flags & KV_DIALOG)) {
        n=escape(i);
        if (n!=NONE) press(i,n);
        return;
    }
    client_note(i,KV_KEY,id,0,key,0);
}
