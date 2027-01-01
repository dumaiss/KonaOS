/** Foreground menu tracking. Only one transient surface owns page one. */
#include "kos/ui.h"
#include "kos/gfx.h"

/** Packed cup bitmap. One byte encodes a pair of identical pixels. */
static const uint8_t cup[] = {
        0x33, 0x33, 0x33, 0x00, 0x33, 0x33, 0x00, 0x33, 0x33, 0x33, 0x33, 0x33,
        0x33, 0x33, 0x00, 0x33, 0x33, 0x33, 0x33, 0x00, 0x33, 0x33, 0x33, 0x33,
        0x33, 0x33, 0x33, 0x00, 0x33, 0x33, 0x00, 0x33, 0x33, 0x33, 0x33, 0x33,
        0x33, 0x33, 0x33, 0x33, 0x33, 0x33, 0x33, 0x33, 0x33, 0x33, 0x33, 0x33,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x33,
        0x00, 0x33, 0x33, 0x33, 0x33, 0x33, 0x33, 0x00, 0x33, 0x33, 0x00, 0x33,
        0x00, 0x33, 0x33, 0x33, 0x33, 0x33, 0x33, 0x00, 0x00, 0x00, 0x00, 0x33,
        0x33, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x33, 0x33, 0x33, 0x33, 0x33,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

#define NONE 255
static const struct gfx_text_style ink = {UI_BLACK, UI_WHITE, 0, GFX_FONT_6X8};
static const struct gfx_text_style grey = {UI_DARK, UI_WHITE, 0, GFX_FONT_6X8};

/** The cup is a single packed upload. End even on a short write. */
static int draw_cup(void)
{
    int rc = gfx_upload_begin(10, 1, 24, 9);
    int n;
    if (rc < 0) return rc;
    n = gfx_upload_write(cup, sizeof cup);
    rc = gfx_upload_end();
    return n == sizeof cup ? rc : -KOS_EIO;
}

/** Draw the full bar rule independently of title contents. */
static int bar_rule(void)
{
    return gfx_fill_rect(0, 10, UI_WIDTH, 1, UI_BLACK, GFX_OP_COPY);
}

int ui_bar(struct ui_menu *m, const struct ui_heading *bar, uint8_t count)
{
    int rc;
    m->bar = bar;
    m->count = count;
    m->open = m->context = 0;
    m->lit = m->held = m->suppress = 0;
    rc = gfx_fill_rect(0, 0, UI_WIDTH, 10, UI_WHITE, GFX_OP_COPY);
    if (!rc) rc = bar_rule();
    while (!rc && count--) {
        rc = bar->title ? gfx_text(bar->x + 6, 1, bar->title, &ink) : draw_cup();
        ++bar;
    }
    return rc;
}

/** Invert only UI greys inside the active heading. */
static int invert(int x, int y, int width)
{
    return gfx_fill_rect(x, y, width, 10, UI_WHITE, GFX_OP_XOR);
}

/** The title belongs to the bar and lies outside the saved popup. */
static int title(struct ui_menu *m)
{
    return m->context ? 0 : invert(m->open->x, 0, m->open->span);
}

/** Restore before publication. A failed copy abandons this session. */
static int close_menu(struct ui_menu *m, int result)
{
    int rc = title(m);
    if (!rc) rc = gfx_copy_rect(m->x, 256, m->x, m->y,
                                m->open->width, m->height);
    m->held = 0;
    m->open = 0;
    return rc < 0 ? rc : result;
}

/**
 * Fit the pane inside the screen. The application keeps its contents
 * frozen while the active popup borrows the first page-one rows.
 *
 * Implementation walkthrough:
 * 1. Measure before clamping so every command remains reachable.
 * 2. Save exactly those pixels before drawing the frame and surface.
 * 3. Advance by each row height. A failure abandons the current session.
 */
static int popup(struct ui_menu *m, const struct ui_heading *h, int x, int y)
{
    const struct ui_item *p;
    int rc, w = h->width;
    uint8_t i;
    /* Phase 1. Both separators and commands determine the final bounds. */
    m->open = h;
    m->height = 2;
    m->row = NONE;
    for (i = 0; i < h->count; ++i)
        m->height += h->items[i].text ? 10 : 5;
    if (x + w > UI_WIDTH) x = UI_WIDTH - w;
    if (y + m->height > UI_HEIGHT) y = UI_HEIGHT - m->height;
    m->x = x;
    m->y = y;
    /* Phase 2. Ordered copies also serialize reuse after a heading change. */
    rc = gfx_copy_rect(x, y, x, 256, w, m->height);
    if (!rc) rc = gfx_fill_rect(x, y, w, m->height, UI_BLACK, GFX_OP_COPY);
    if (!rc) rc = gfx_fill_rect(x + 2, ++y, w - 4, m->height - 2, UI_WHITE, GFX_OP_COPY);
    /* Phase 3. Leave the one-line frame outside the highlight region. */
    for (i = 0; !rc && i < h->count; ++i) {
        p = &h->items[i];
        if (p->text) {
            rc = gfx_text(x + 8, y + 1, p->text, p->disabled ? &grey : &ink);
            y += 10;
        } else {
            rc = gfx_fill_rect(x + 4, y + 2, w - 8, 1, UI_DARK, GFX_OP_COPY);
            y += 5;
        }
    }
    return rc < 0 ? rc : UI_CONSUMED;
}

/** Both titles are disjoint from the saved rectangle. Invert the new
 * one before close_menu so the user sees the switch before the slower
 * background copy. Restore the old popup before saving the next one. */
static int heading(struct ui_menu *m, uint8_t index)
{
    const struct ui_heading *h = m->bar + index;
    int rc = invert(h->x, 0, h->span);
    if (rc < 0) return rc;
    if (m->open) {
        uint8_t held = m->held;
        rc = close_menu(m, UI_CONSUMED);
        if (rc < 0) return rc;
        m->held = held;
    }
    m->index = index;
    m->context = 0;
    return popup(m, h, h->x, UI_BAR_HEIGHT);
}

/** Hit testing and keyboard focus use identical variable-height rows. */
static int top(struct ui_menu *m, uint8_t row)
{
    int y = m->y + 1;
    const struct ui_item *p = m->open->items;
    while (row--) y += (p++)->text ? 10 : 5;
    return y;
}

/** Repaint only the two changing strips. Solid byte fills and opaque
 * text yield the same inverted pixels as a slower per-dot XOR. */
static int strip(struct ui_menu *m, uint8_t lit)
{
    static const struct gfx_text_style reverse = {UI_WHITE, UI_BLACK, 0, GFX_FONT_6X8};
    int rc = gfx_fill_rect(m->x + 2, m->row_y, m->open->width - 4, 10,
                           lit ? UI_BLACK : UI_WHITE, GFX_OP_COPY);
    if (rc < 0) return rc;
    return gfx_text(m->x + 8, m->row_y + 1, m->open->items[m->row].text,
                    lit ? &reverse : &ink);
}

/** Toggle just the old and new active strips. NONE clears the highlight. */
static int highlight(struct ui_menu *m, uint8_t row)
{
    int rc = 0;
    if (row == m->row) return UI_CONSUMED;
    if (m->row != NONE) rc = strip(m, 0);
    m->row = row;
    if (!rc && row != NONE) {
        m->row_y = top(m, row);
        rc = strip(m, 1);
    }
    return rc < 0 ? rc : UI_CONSUMED;
}

/** A single bounded cycle handles disabled-only and empty menus. */
static int step_row(struct ui_menu *m, uint8_t up)
{
    uint8_t n = m->open->count, left = n, i = m->row;
    const struct ui_item *p;
    while (left--) {
        if (up) i = !i || i == NONE ? n - 1 : i - 1;
        else i = i == NONE || i + 1 == n ? 0 : i + 1;
        p = &m->open->items[i];
        if (p->text && !p->disabled) return highlight(m, i);
    }
    return UI_CONSUMED;
}

/**
 * The caller has already consumed coincident button changes and excluded
 * Enter on an empty focus. No second handler sees this sample.
 *
 * Implementation walkthrough:
 * 1. Close on Escape or deliver exactly the currently focused row.
 * 2. Wrap left and right across headings, retaining a context target.
 * 3. Find an enabled row, starting at the top after a heading change.
 */
static int navigate(struct ui_menu *m, int key)
{
    uint8_t i = m->index;
    int rc;
    /* Phase 1. Restore covered pixels before handing back a command. */
    if (key == KEY_ESC) return close_menu(m, UI_CONSUMED);
    if (key == '\r' && m->row != NONE)
        return close_menu(m, m->open->items[m->row].command);
    /* Phase 2. Stop immediately on failed restoration or repaint. */
    if (key == KEY_LEFT || key == KEY_RIGHT) {
        if (m->context) return UI_CONSUMED;
        if (key == KEY_LEFT) i = i ? i - 1 : m->count - 1;
        else if (++i == m->count) i = 0;
        rc = heading(m, i);
        if (rc < 0) return rc;
    }
    /* Phase 3. A newly opened heading has no prior row. */
    return step_row(m, key == KEY_UP);
}

/** Return the row under the hot pair, excluding borders and inert rows. */
static uint8_t hit(struct ui_menu *m, int x, int y)
{
    uint8_t i;
    int dy = y - m->y - 1;
    const struct ui_item *p = m->open->items;
    if (x < m->x + 2 || x >= m->x + m->open->width - 2 || dy < 0) return NONE;
    for (i = 0; i < m->open->count; ++i, ++p) {
        dy -= p->text ? 10 : 5;
        if (dy < 0) return p->text && !p->disabled ? i : NONE;
    }
    return NONE;
}

/** Find only a real title, ignoring the bar's unused space. */
static uint8_t title_hit(struct ui_menu *m, int x)
{
    const struct ui_heading *h = m->bar;
    uint8_t i;
    for (i = 0; i < m->count; ++i, ++h)
        if (x >= h->x && x < h->x + h->span) return i;
    return NONE;
}

/**
 * Track a press, latched menu or context opening through one report.
 *
 * Implementation walkthrough:
 * 1. Resolve fresh gestures with right priority and no hover opening.
 * 2. Consume context release or abort chords before processing left input.
 * 3. Use the release position for commits, independent of key focus.
 */
static int track(struct ui_menu *m, const struct ui_event *e,
                 const struct ui_heading *context)
{
    uint8_t left = e->pressed & MOUSE_LEFT, right = e->pressed & MOUSE_RIGHT;
    uint8_t down = e->buttons & MOUSE_LEFT;
    uint8_t i = e->y < 10 ? title_hit(m, e->x) : NONE;

    /* Phase 1. A collapsed press/up leaves a title or context latched. */
    if (!m->open) {
        m->context = 0;
        if (right && context) {
            m->context = context;
            m->held = e->buttons ? MOUSE_RIGHT : 0;
            return popup(m, context, e->x & ~1, e->y);
        }
        if (right || !left || i == NONE) return UI_PASS;
        m->held = down;
        return heading(m, i);
    }
    /* Phase 2. Never retarget an opening right-click. */
    if (right || (m->held == MOUSE_RIGHT && left)) {
        m->suppress = e->buttons;
        return close_menu(m, UI_CONSUMED);
    }
    if (m->held == MOUSE_RIGHT) {
        if (!e->buttons) m->held = 0;
        return UI_CONSUMED;
    }
    /* Phase 3. A title remains open on release. An outside press closes
     * immediately, swallowing the eventual button-up. */
    if (left) m->held = MOUSE_LEFT;
    if (!m->context && i != NONE) {
        m->held = down;
        return i == m->index ? highlight(m, NONE) : heading(m, i);
    }
    i = hit(m, e->x, e->y);
    if (left && i == NONE) {
        m->suppress = e->buttons;
        return close_menu(m, UI_CONSUMED);
    }
    if (m->held && !down)
        return close_menu(m, i == NONE ? UI_CONSUMED : m->open->items[i].command);
    return highlight(m, i);
}

/**
 * Resolve exactly one owner for the entire sample.
 *
 * Implementation walkthrough:
 * 1. Disarm a lost pointer and drain stale buttons independently of keys.
 * 2. Keyboard transitions supersede any pointer action in the same sample.
 * 3. Forward only significant pointer changes. A stationary pointer must
 *    not steal keyboard focus on wheel or unrelated key input.
 */
int ui_menu_event(struct ui_menu *m, const struct ui_event *e,
                  const struct ui_heading *context)
{
    int key = e->key, rc;
    uint8_t blocked = m->suppress != 0;

    /* Phase 1. Missing presence can masquerade as a button release. */
    if (!e->present && m->held) {
        m->suppress = 1;
        return close_menu(m, UI_CONSUMED);
    }
    if (blocked && e->present && !e->buttons) m->suppress = 0;
    /* Phase 2. Begin or navigate. Enter with no focused row is inert. */
    if (!m->open && (key == 'm' || key == 'M')) {
        m->suppress = e->buttons || (blocked && !e->present);
        rc = heading(m, 0);
        return rc < 0 ? rc : step_row(m, 0);
    }
    if (m->open && (key == KEY_ESC || key == KEY_UP || key == KEY_DOWN ||
        key == KEY_LEFT || key == KEY_RIGHT || key == '\r')) {
        m->held = 0;
        m->suppress = e->buttons || (blocked && !e->present);
        if (key == '\r' && m->row == NONE) return UI_CONSUMED;
        return navigate(m, key);
    }
    /* Phase 3. Escape at idle belongs to the application. */
    if (!m->open && key == KEY_ESC) return UI_PASS;
    if (blocked) return UI_CONSUMED;
    if (!e->present || !(e->pressed || e->released || e->moved))
        return m->open ? UI_CONSUMED : UI_PASS;
    return track(m, e, context);
}
