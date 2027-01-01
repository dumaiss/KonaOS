/** Front-to-back picking and bounded title capture on a grey desktop. */
#include "kos/ui.h"
#include "kos/gfx.h"

/** Remove id from order if present. */
static void unlist(struct ui_windows *d, uint8_t id)
{
    uint8_t i, j;
    for (i = 0; i < d->count; ++i) {
        if (d->order[i] == id) {
            for (j = i; j + 1 < d->count; ++j) d->order[j] = d->order[j + 1];
            --d->count;
            return;
        }
    }
}

void ui_window_focus(struct ui_windows *d, uint8_t id)
{
    if (id < UI_WINDOWS && d->slot[id].open) {
        unlist(d, id);
        d->order[d->count++] = id;
    }
    d->front = d->count ? d->order[d->count - 1] : id;
    d->clicked = 0;
}

void ui_window_open(struct ui_windows *d, uint8_t id, const struct ui_rect *r)
{
    struct ui_window *w = &d->slot[id];
    w->bounds = *r;
    w->saved = *r;
    w->open = 1;
    w->full = 0;
    ui_window_focus(d, id);
}

void ui_window_back(struct ui_windows *d, uint8_t close)
{
    uint8_t id = d->front;
    if (close) {
        d->slot[id].open = 0;
        unlist(d, id);
    } else if (d->count > 1) {
        uint8_t i;
        unlist(d, id);
        for (i = d->count; i > 0; --i) d->order[i] = d->order[i - 1];
        d->order[0] = id;
        ++d->count;
    }
    d->front = d->count ? d->order[d->count - 1] : 0;
    d->clicked = 0;
}

void ui_window_full(struct ui_windows *d)
{
    static const struct ui_rect desktop = {0, UI_BAR_HEIGHT, UI_WIDTH, UI_HEIGHT};
    struct ui_window *w = &d->slot[d->front];
    w->full ^= 1;
    w->bounds = w->full ? desktop : w->saved;
    d->clicked = 0;
}

uint8_t ui_target(const struct ui_windows *d, int x, int y)
{
    uint8_t i = d->count;
    while (i--) {
        uint8_t id = d->order[i];
        const struct ui_window *w = &d->slot[id];
        const struct ui_rect *r = &w->bounds;
        if (w->open && x >= r->left && x < r->right &&
            y >= r->top && y < r->bottom) return id;
    }
    return UI_DESKTOP;
}

/**
 * Implementation walkthrough:
 * 1. Resolve the title before looking at the working area. Hidden
 *    controls revert to ordinary title surface on a rear window.
 * 2. Exclude border rules before assigning a content hit.
 * 3. Reserve the same gutter at both depths. Only the front responds
 *    to the eight-line arrow ends and the intervening track.
 */
uint8_t ui_part(const struct ui_window *w, uint8_t active, int x, int y)
{
    const struct ui_rect *r = &w->bounds;
    int a = x - r->left, b = r->right - x;
    int v = y - r->top;
    /* Phase 1. The lower title rule stays part of the grab area. */
    if (v < 12) {
        if (active && v >= 3 && v < 10) {
            if (a >= 6 && a < 22) return UI_CLOSE;
            if (b > 6 && b <= 22) return UI_FULL;
        }
        return UI_TITLE;
    }
    /* Phase 2. Right distances include the hot pixel itself. */
    if (a < 2 || b <= 2 || y == r->bottom - 1) return 0;
    if (b > 18) return UI_CONTENT;
    /* Phase 3. Leave the separator inert even in front. */
    if (!active || b > 16) return 0;
    if (v < 20) return UI_UP;
    return y >= r->bottom-9 ? UI_DOWN : UI_TRACK;
}

/** Emit the next disjoint band only if it has positive area. */
static uint8_t band(struct ui_rect *r, int x, int y, int right, int bottom)
{
    if (x >= right || y >= bottom) return 0;
    r->left = x;
    r->top = y;
    r->right = right;
    r->bottom = bottom;
    return 1;
}

uint8_t ui_exposed(struct ui_rect *out, const struct ui_rect *a, const struct ui_rect *b)
{
    struct ui_rect r;
    uint8_t n;
    if (!ui_intersect(&r, a, b)) {
        *out = *a;
        return 1;
    }
    n = band(out, a->left, a->top, a->right, r.top);
    n += band(out+n, a->left, r.bottom, a->right, a->bottom);
    n += band(out+n, a->left, r.top, r.left, r.bottom);
    return n + band(out+n, r.right, r.top, a->right, r.bottom);
}

int ui_tile(const struct ui_rect *dst, const struct ui_rect *clip, int sx, int sy)
{
    struct ui_rect r;
    if (!ui_intersect(&r, dst, clip)) return 0;
    return gfx_copy_rect(sx + r.left - dst->left, sy + r.top - dst->top,
                         r.left, r.top, r.right-r.left, r.bottom-r.top);
}

/** Corners belong only to the horizontal spans so XOR is reversible. */
static int outline(const struct ui_rect *r)
{
    int x = r->left, y = r->top, w = r->right - x, h = r->bottom - y;
    int rc = gfx_fill_rect(x,y,w,1,UI_WHITE,GFX_OP_XOR);
    if (!rc) rc = gfx_fill_rect(x,y+h-1,w,1,UI_WHITE,GFX_OP_XOR);
    if (!rc) rc = gfx_fill_rect(x,y+1,2,h-2,UI_WHITE,GFX_OP_XOR);
    if (!rc) rc = gfx_fill_rect(x+w-2,y+1,2,h-2,UI_WHITE,GFX_OP_XOR);
    return rc;
}

/** Compute motion relative to the press, preserving the grab point
 * across a clamped excursion and rounding only the final horizontal delta. */
static void translate(struct ui_rect *out, const struct ui_rect *r, int dx, int dy)
{
    dx &= ~1;
    if (dx < -r->left) dx = -r->left;
    if (dx > UI_WIDTH-r->right) dx = UI_WIDTH-r->right;
    if (dy < UI_BAR_HEIGHT-r->top) dy = UI_BAR_HEIGHT-r->top;
    if (dy > UI_HEIGHT-r->bottom) dy = UI_HEIGHT-r->bottom;
    out->left = r->left + dx;
    out->top = r->top + dy;
    out->right = r->right + dx;
    out->bottom = r->bottom + dy;
}

/**
 * Implementation walkthrough:
 * 1. Recognize two nearby title clicks within about half a second.
 * 2. Remove any previous outline before cancellation or movement.
 * 3. Publish bounds only at release, including a final motion delta.
 * A failed XOR leaves the display unusable until reconstructed.
 */
int ui_title_event(struct ui_windows *d, const struct ui_event *e, uint32_t now)
{
    struct ui_window *w = &d->slot[d->front];
    int dx = e->x - d->x, dy = e->y - d->y, rc;
    uint8_t near = dx >= -3 && dx <= 3 && dy >= -2 && dy <= 2;
    /* Phase 1. Collapsed clicks use the same pair of press times. */
    if (!d->tracking) {
        if (d->clicked && near && now - d->when <= 19531UL) {
            d->clicked = 0;
            return UI_FULL;
        }
        d->x = e->x;
        d->y = e->y;
        d->when = now;
        d->tracking = e->buttons & MOUSE_LEFT;
        d->clicked = !d->tracking;
        return 0;
    }
    /* Phase 2. A lost pointer never commits stale coordinates. */
    if (d->outline) {
        rc = outline(&d->pending);
        if (rc < 0) return rc;
    }
    d->tracking = 0;
    if (!e->present || e->key == KEY_ESC || (e->pressed & MOUSE_RIGHT)) {
        d->outline = 0;
        return 0;
    }
    /* Phase 3. Once motion crosses the threshold keep tracking back
     * through the starting point. A full frame cannot leave the desktop. */
    d->tracking = e->buttons & MOUSE_LEFT;
    if (!d->outline && (near || w->full)) {
        d->clicked = !d->tracking && near;
        return 0;
    }
    translate(&d->pending, &w->bounds, dx, dy);
    d->outline = d->tracking;
    if (d->tracking) return outline(&d->pending);
    w->bounds = d->pending;
    w->saved = d->pending;
    return UI_MOVED;
}
