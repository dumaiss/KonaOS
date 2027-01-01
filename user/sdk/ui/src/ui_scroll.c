/** Single-owner vertical thumb with a delayed content commit. */
#include "kos/ui.h"

/** Round a ratio to the nearest line. The largest intermediate is
 * 212*255+127. A scrollable track always has positive travel. */
static uint8_t scale(uint8_t n, uint8_t span, uint8_t range)
{
    return ((unsigned int)n*span+(range>>1))/range;
}

void ui_scroll_set(struct ui_scroll *s, uint8_t start, uint8_t length,
                   uint8_t visible, uint8_t total, uint8_t offset)
{
    s->offset=offset;
    s->tracking=s->limit=0;
    s->start=s->top=start;
    s->size=length;
    if (total<=visible) return;
    s->limit=total-visible;
    s->size=(unsigned int)length*visible/total;
    if (s->size<4) s->size=4;
    s->travel=length-s->size;
    s->top+=scale(offset,s->travel,s->limit);
}

/**
 * Implementation walkthrough:
 * 1. Page outside the thumb or retain the pressed line inside it.
 * 2. Cancel before considering final motion. Clip relative to the original
 *    grab, so overshoot never moves the point where the thumb is held.
 * 3. At release preserve an unchanged position even on dense tracks where
 *    several input offsets map to one pixel.
 */
int ui_scroll_event(struct ui_scroll *s, const struct ui_event *e)
{
    int y=e->y;
    /* Phase 1. A collapsed click has no subsequent release to await. */
    if (!s->tracking) {
        if (!s->limit) return 0;
        if (y<s->top) return -1;
        if (y>=s->top+s->size) return 1;
        s->origin=s->top;
        s->grab=y-s->top;
        s->tracking=e->buttons & MOUSE_LEFT;
        return 0;
    }
    /* Phase 2. A missing device can look like a button-up. */
    s->tracking=0;
    if (!e->present || e->key==KEY_ESC ||
        ((e->pressed|e->buttons)&MOUSE_RIGHT)) {
        s->top=s->origin;
        return 0;
    }
    y-=s->grab+s->start;
    if (y<0) y=0;
    if (y>s->travel) y=s->travel;
    s->top=s->start+y;
    /* Phase 3. Only the caller changes the scrolled surface. */
    s->tracking=e->buttons & MOUSE_LEFT;
    if (!s->tracking && s->top!=s->origin)
        s->offset=scale(y,s->limit,s->travel);
    return 0;
}
