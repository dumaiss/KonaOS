/** Direct keyboard and relative mouse sampling. No terminal ownership. */
#include "kos.h"
#include "kos/ui.h"
#include "kos/gfx.h"

int ui_poll(struct mouse *m, struct ui_event *e)
{
    int x = m->x, y = m->y;
    uint8_t buttons = m->buttons;
    /* Sample the keyboard last so multi-byte navigation can dispatch
     * without another device request after the key has arrived. */
    int key, changed = mouse_track(m);
    if (changed < 0) return changed;
    key = ui_key_poll();
    if (key < 0) return key;
    if (!key && !changed) return 0;
    e->key = key;
    e->x = m->x;
    e->y = m->y;
    e->moved = x != m->x || y != m->y;
    e->present = m->present;
    e->pressed = m->pressed;
    e->buttons = m->buttons;
    e->released = m->released | ((buttons | m->pressed) & ~m->buttons);
    m->released = 0;
    e->wheel = m->wheel;
    m->pressed = 0;
    m->wheel = 0;
    return 1;
}

int ui_wait(struct mouse *m, struct ui_event *e)
{
    int rc;
    while (!(rc = ui_poll(m, e))) {
        rc = ui_key_wait(1);
        if (rc < 0) break;
    }
    return rc;
}

/**
 * Confine the whole event to the default button.
 *
 * Implementation walkthrough:
 * 1. Disarm on lost presence, a chord or a keyboard transition.
 * 2. Ignore held input across transitions. Only a new left press inside
 *    can arm the button. Capture survives moving out and back.
 * 3. Toggle just the button face when feedback changes. On dismissal the
 *    caller restores the entire covered rectangle before resuming dispatch.
 */
int ui_dialog_event(struct ui_menu *m, const struct ui_event *e,
                    const struct ui_rect *face)
{
    uint8_t inside = e->x >= face->left && e->x < face->right &&
                     e->y >= face->top && e->y < face->bottom;
    uint8_t active;
    int rc;

    /* Phase 1. Losing presence is never an intentional release. */
    if (e->key == KEY_ESC || e->key == '\r') {
        m->suppress = e->buttons || ((m->held || m->suppress) && !e->present);
        m->lit = m->held = 0;
        return 1;
    }
    if ((!e->present && m->held) || (e->pressed & MOUSE_RIGHT)) {
        m->held = 0;
        m->suppress = !e->present || e->buttons;
    } else if (m->suppress) {
        /* Phase 2. A trusted all-up sample ends suppression. */
        if (e->present && !e->buttons) m->suppress = 0;
    } else if (e->present) {
        if ((e->pressed & MOUSE_LEFT) && inside) m->held = MOUSE_LEFT;
        if (m->held && !(e->buttons & MOUSE_LEFT)) {
            m->held = 0;
            if (inside) { m->lit = 0; return 1; }
        }
    }
    /* Phase 3. Feedback state belongs to the captured button only. */
    active = m->held && inside;
    if (active != m->lit) {
        rc = gfx_fill_rect(face->left, face->top, face->right - face->left,
                           face->bottom - face->top, UI_WHITE, GFX_OP_XOR);
        if (rc < 0) return rc;
        m->lit = active;
    }
    return 0;
}
