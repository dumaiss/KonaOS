/** A draft can be discarded without rolling back any caller state. */
#include "kos/ui.h"
#include "kos/gfx.h"

int ui_edit_key(char *text, uint8_t limit, int key)
{
    uint8_t n = 0;
    if (!text || !limit || limit == 255) return -KOS_EINVAL;
    while (text[n]) {
        if (n == limit) return -KOS_EINVAL;
        ++n;
    }
    if (key == KEY_ESC) return UI_EDIT_CANCEL;
    if (key == '\r') return UI_EDIT_ACCEPT;
    if (key == 8 || key == 127 || key == KEY_DELETE) {
        if (!n) return UI_EDIT_IDLE;
        --n;
    } else {
        if (key < 32 || key > 255) return UI_EDIT_IDLE;
        if (n == limit) return -KOS_ENOSPC;
        text[n++] = (char)key;
    }
    text[n] = 0;
    return UI_EDIT_CHANGED;
}

/** Keep pointer capture and button feedback in the shared dismissal tracker. */
int ui_confirm_event(struct ui_menu *m, const struct ui_event *e,
                     const struct ui_rect *face, int affirmative)
{
    struct ui_event pointer;
    int action = 0;
    if (e->key == KEY_ESC || (!m->suppress && e->present && (e->pressed & MOUSE_RIGHT)))
        action = UI_CONFIRM_CANCEL;
    else if (affirmative && e->key == affirmative)
        action = UI_CONFIRM_ACCEPT;
    if (action) {
        m->suppress = !e->present || e->buttons;
        m->held = m->lit = 0;
        return action;
    }
    pointer = *e;
    pointer.key = 0;
    return ui_dialog_event(m, &pointer, face);
}

/** Repaint both spans so progress can restart or retreat without old pixels. */
int ui_progress(const struct ui_rect *r, int complete)
{
    struct ui_rect span = *r;
    int rc;
    span.right = span.left + complete;
    rc = ui_fill(&span,r,UI_DARK);
    if (rc) return rc;
    span.left = span.right;
    span.right = r->right;
    return ui_fill(&span,r,UI_WHITE);
}
