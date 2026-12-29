/** Order and frames of the windows, and moving or sizing with an outline.
 * Nothing here repaints a window: scene.c does that afterwards. */
#include "desk.h"
#include "kos/keyboard.h"

struct ui_windows desk;

static void unlist(uint8_t id)
{
    uint8_t i;
    for (i=0; i<desk.count; ++i)
        if (desk.order[i]==id) {
            --desk.count;
            memmove(desk.order+i,desk.order+i+1,desk.count-i);
            return;
        }
}

void window_front(uint8_t id)
{
    desk.slot[id].open=1;
    unlist(id);
    desk.order[desk.count++]=id;
    desk.front=id;
    desk.clicked=0;
}

void window_back(uint8_t close)
{
    uint8_t id=desk.front;
    unlist(id);
    if (close) desk.slot[id].open=0;
    else {
        memmove(desk.order+1,desk.order,desk.count++);
        desk.order[0]=id;
    }
    desk.front=desk.count ? desk.order[desk.count-1] : 0;
    desk.clicked=0;
}

uint8_t window_at(int x, int y)
{
    uint8_t i=desk.count,id;
    const struct ui_rect *r;
    while (i--) {
        id=desk.order[i];
        r=&desk.slot[id].bounds;
        if (x>=r->left && x<r->right && y>=r->top && y<r->bottom) return id;
    }
    return NONE;
}

/** Corners belong to the horizontal lines, so that inverting twice restores
 * every pixel. */
static void outline(void)
{
    const struct ui_rect *r=&desk.pending;
    int x=r->left,y=r->top,w=r->right-x,h=r->bottom-y;
    clip=&desktop;
    invert(x,y,w,1);
    invert(x,y+h-1,w,1);
    invert(x,y+1,2,h-2);
    invert(x+w-2,y+1,2,h-2);
}

static int limit(int v, int low, int high)
{
    return v<low ? low : v>high ? high : v;
}

/** The outline for a distance from the start. */
static void place(int dx, int dy)
{
    const struct ui_rect *r=&desk.slot[desk.front].bounds;
    struct ui_rect *o=&desk.pending;
    dx&=~1;
    *o=*r;
    if (desk.tracking==TRACK_SIZE) {
        o->right=limit(r->right+dx,r->left+KV_MIN_WIDTH,UI_WIDTH);
        o->bottom=limit(r->bottom+dy,r->top+KV_MIN_HEIGHT,UI_HEIGHT);
        return;
    }
    dx=limit(dx,-r->left,UI_WIDTH-r->right);
    dy=limit(dy,UI_BAR_HEIGHT-r->top,UI_HEIGHT-r->bottom);
    o->left+=dx;
    o->right+=dx;
    o->top+=dy;
    o->bottom+=dy;
}

/** Keys move the start, so mouse and arrows can be mixed. */
void track_start(uint8_t mode, const struct ui_event *e)
{
    desk.x=e->x;
    desk.y=e->y;
    desk.tracking=mode;
    desk.outline=1;
    desk.clicked=0;
    place(0,0);
    outline();
}

/** The first press on a title. A second one within half a second counts as
 * a double click. */
uint8_t track_title(const struct ui_event *e, uint32_t now)
{
    int dx=e->x-desk.x,dy=e->y-desk.y;
    if (desk.clicked && dx>=-3 && dx<=3 && dy>=-2 && dy<=2 && now-desk.when<=19531UL) {
        desk.clicked=0;
        return TRACK_TWICE;
    }
    desk.x=e->x;
    desk.y=e->y;
    desk.when=now;
    desk.tracking=e->buttons & MOUSE_LEFT ? TRACK_TITLE : 0;
    desk.clicked=!desk.tracking;
    return 0;
}

/**
 * Implementation walkthrough:
 * 1. Take the old outline away before anything else.
 * 2. A lost mouse ends dragging. Moving by the menu also works with keys.
 * 3. A title that has hardly moved is a click. Otherwise the new frame
 *    counts when the button is released, or at Enter or a click.
 */
uint8_t track_event(const struct ui_event *e)
{
    struct ui_window *w=desk.slot+desk.front;
    uint8_t title=desk.tracking==TRACK_TITLE,done;
    int dx,dy;
    /* Phase 1. */
    if (desk.outline) outline();
    /* Phase 2. */
    if (e->key==KEY_ESC || (e->pressed & MOUSE_RIGHT) || (title && !e->present)) {
        desk.tracking=desk.outline=0;
        return 0;
    }
    if (title) done=!(e->buttons & MOUSE_LEFT);
    else {
        done=e->key=='\r' || (e->pressed & MOUSE_LEFT);
        switch (e->key) {
        case KEY_LEFT: desk.x+=8; break;
        case KEY_RIGHT: desk.x-=8; break;
        case KEY_UP: desk.y+=4; break;
        case KEY_DOWN: desk.y-=4; break;
        }
    }
    /* Phase 3. */
    dx=e->x-desk.x;
    dy=e->y-desk.y;
    if (!desk.outline && dx>=-3 && dx<=3 && dy>=-2 && dy<=2) {
        if (done) {
            desk.tracking=0;
            desk.clicked=1;
        }
        return 0;
    }
    place(dx,dy);
    if (!done) {
        desk.outline=1;
        outline();
        return 0;
    }
    desk.tracking=desk.outline=0;
    w->bounds=w->saved=desk.pending;
    return TRACK_DONE;
}
