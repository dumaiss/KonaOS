/** Keys, clicks and wheel for the widgets. Nothing here waits for the
 * program: it only learns afterwards what has happened. */
#include "act.h"
#include "kos/keyboard.h"
#include "kos/timer.h"

/** Repeat of a held arrow, in ticks of 6.4 ms. */
#define DELAY 60u
#define REPEAT 2u
#define GRID_REPEAT 8u /* a held mouse outside of a grid */
#define DOUBLE 19531UL /* half a second of the timer */
#define ROWS_WAIT 3906UL /* a tenth of it */
#define KEYS_MOST 32u

uint16_t input_delay;
uint8_t input_held;     /* LIST_UP and so on, LIST_ROW for a button, or zero */
static uint8_t in,on;   /* window and record under a held button */
static int grab;
static uint16_t dragged,began,across_at;
static uint8_t clicked,clicked_on; /* window plus one, and record */
static uint16_t clicked_row,clicked_column;
static uint32_t when;

static int run_key,other_key,last_key;
static uint8_t key_times; /* of the last event */
static uint32_t run_since;
uint8_t keys_wait;        /* how often run_key has come */

/**
 * Implementation walkthrough:
 * 1. Read the keyboard and count equal keys, up to the first other one.
 * 2. In a list a repeated key waits for the rows of its last step, so that
 *    they can be read. A program that does not answer cannot hold it long.
 * 3. What has come of an arrow is one step there. Everything else, as in a
 *    menu, takes its keys one by one.
 */
int input_next(void)
{
    uint32_t now;
    uint8_t list=0;
    int key;
    /* Phase 1. */
    while (!other_key && keys_wait<KEYS_MOST) {
        key=ui_key_poll();
        if (key<0) return key;
        if (!key) break;
        if (!keys_wait) {
            run_key=key;
            (void)timer_now(timer,&run_since);
        }
        if (key==run_key) ++keys_wait;
        else other_key=key;
    }
    if (!keys_wait) return 0;
    /* Phase 2. */
    key=run_key;
    (void)timer_now(timer,&now);
    if ((key==KEY_UP || key==KEY_DOWN || key==KEY_PGUP || key==KEY_PGDN) &&
        desk.count && !desk.tracking && !menu_open()) list=list_waits(desk.front);
    if (key==last_key && list==2 && now-run_since<ROWS_WAIT) return 0;
    last_key=key;
    run_since=now;
    /* Phase 3. */
    key_times=list ? keys_wait : 1;
    keys_wait-=key_times;
    if (!keys_wait && other_key) {
        run_key=other_key;
        keys_wait=1;
        other_key=0;
    }
    return key;
}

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
    echo_stop();
}

/** Report a selection made by the user. */
static void choose(uint8_t i, uint8_t n, uint8_t id, uint16_t row)
{
    if (list_select(i,n,row,1)) client_note(i,KV_WIDGET,id,KV_CHANGED,row,0);
}

/** Scroll. The value of a scrollbar is for the program. */
static void scroll(uint8_t i, uint8_t n, int32_t pos)
{
    struct list_hit h;
    uint8_t id;
    if (!list_scroll(i,n,pos) || kind(i,n,&id)!=KV_SCROLLBAR) return;
    list_hit(i,n,0,0,&h);
    client_note(i,KV_WIDGET,id,KV_CHANGED,h.pos,0);
}

/** The mouse is held in a grid. Report each new place once. The grid may
 * have been scrolled by the program. */
static void cells(uint8_t reason)
{
    struct list_hit h;
    uint8_t id;
    if (kind(in,on,&id)!=KV_GRID) return;
    grid_hit(in,on,e.x,e.y,&h);
    if (reason==KV_DRAG && h.row==dragged && h.column==across_at) return;
    dragged=h.row;
    across_at=h.column;
    client_note(in,KV_WIDGET,id,reason,h.column,h.row);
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
    scroll(in,on,pos);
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
    if (k==KV_LIST || k==KV_GRID || k==KV_SCROLLBAR) list_hit(i,n,e->x,e->y,&h);
    if (e->pressed & MOUSE_RIGHT) {
        if (k==KV_INPUT) {
            widget_focus(i,n);
            popup_widget=POPUP_FIELD;
        }
        if (!(k==KV_LIST && h.part==LIST_ROW) && !(k==KV_GRID && h.part==LIST_CELLS)) return;
        /* A grid is the program's own, with all its buttons. */
        if (k==KV_GRID) popup_due=0;
        widget_focus(i,n);
        if (k==KV_LIST) choose(i,n,id,h.row);
        client_note(i,KV_WIDGET,id,KV_RIGHT_CLICK,h.column,h.row);
        return;
    }
    widget_focus(i,n);
    in=i;
    on=n;
    if (k==KV_INPUT) {
        more_press(i,n,e->x,e->y,0);
        if (e->buttons & MOUSE_LEFT) input_held=LIST_FIELD;
        return;
    }
    if (k!=KV_BUTTON && k!=KV_LIST && k!=KV_GRID && k!=KV_SCROLLBAR) {
        use_press(i,n,e->x,e->y);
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
    if (h.part==LIST_ROW || h.part==LIST_CELLS) {
        (void)timer_now(timer,&now);
        if (clicked==i+1 && clicked_on==n && clicked_row==h.row &&
            clicked_column==h.column && now-when<=DOUBLE) twice=1;
        clicked=twice ? 0 : i+1;
        clicked_on=n;
        clicked_row=h.row;
        clicked_column=h.column;
        when=now;
        if (k==KV_LIST) {
            choose(i,n,id,h.row);
            if (twice) client_note(i,KV_WIDGET,id,KV_OPENED,h.row,0);
            return;
        }
        cells(KV_DOWN);
        if (twice) client_note(i,KV_WIDGET,id,KV_OPENED,h.column,h.row);
        if (e->buttons & MOUSE_LEFT) {
            input_held=LIST_CELLS;
            input_delay=GRID_REPEAT;
        } else cells(KV_UP);
        return;
    }
    if (h.part==LIST_NOTHING) return;
    input_held=h.part;
    if (h.part==LIST_THUMB) {
        grab=h.grab;
        dragged=began=h.pos;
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
    if (input_held==LIST_CELLS) {
        cells(KV_DRAG);
        return;
    }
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
        if (!cancel) dragged=list_drag(in,on,e->x,e->y,grab);
        if (kind(in,on,&id)==KV_SCROLLBAR) {
            scroll(in,on,cancel ? began : dragged);
            if (up) input_held=0;
            return;
        }
        if (up) {
            struct list_hit h;
            list_hit(in,on,0,0,&h);
            input_held=0;
            if (cancel || dragged==h.pos) (void)widget_active(in);
            else (void)list_scroll(in,on,dragged);
        }
        return;
    }
    if (held==LIST_CELLS) cells(up ? KV_UP : KV_DRAG);
    if (held==LIST_FIELD && !cancel) more_press(in,on,e->x,e->y,1);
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
    id=kind(i,n,&id);
    if (id!=KV_LIST && id!=KV_GRID && id!=KV_SCROLLBAR) return;
    list_hit(i,n,e->x,e->y,&h);
    scroll(i,n,(int32_t)h.pos-(e->wheel+(e->wheel<<1)));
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
    case KEY_UP: row-=key_times; break;
    case KEY_DOWN: row+=key_times; break;
    case KEY_PGUP: row-=(uint16_t)h.whole*key_times; break;
    case KEY_PGDN: row+=(uint16_t)h.whole*key_times; break;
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

static uint8_t slider_key(uint8_t i, uint8_t n, int key)
{
    struct list_hit h;
    int32_t pos;
    list_hit(i,n,0,0,&h);
    pos=h.pos;
    switch (key) {
    case KEY_LEFT: case KEY_DOWN: --pos; break;
    case KEY_RIGHT: case KEY_UP: ++pos; break;
    case KEY_PGDN: pos-=h.whole; break;
    case KEY_PGUP: pos+=h.whole; break;
    case KEY_HOME: pos=0; break;
    case KEY_END: pos=h.count; break;
    default: return 0;
    }
    scroll(i,n,pos);
    return 1;
}

uint8_t input_clip(uint8_t i, int key)
{
    uint8_t n=window[i].focus,id;
    return (key==CTRL_A || key==CTRL_C || key==CTRL_V || key==CTRL_X) &&
           kind(i,n,&id)==KV_INPUT && more_key(i,n,key);
}

/** The widget with the focus comes first, then Tab and Enter for the whole
 * window, then the program. A grid leaves every key to the program. */
void input_key(uint8_t i, int key)
{
    uint8_t n=window[i].focus,id=0,k=kind(i,n,&id);
    clicked=0;
    if (k==KV_GRID) {
        uint8_t room=echo_room;
        /* client_note ends the echo. */
        if (client_note(i,KV_KEY,id,0,key,0) && room) {
            room=echo(i,n,key,room);
            echo_room=echo_hold=room;
        }
        return;
    }
    if (k==KV_LIST && list_key(i,n,id,key)) return;
    if (k==KV_SCROLLBAR && slider_key(i,n,key)) return;
    if (k==KV_INPUT && more_key(i,n,key)) return;
    if (k==KV_BUTTON && (key=='\r' || key==' ')) {
        press(i,n);
        return;
    }
    if (k!=NONE && use_key(i,n,key)) return;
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
