/** Keyboard-only graphical menu client. No desktop or directory state. */
#include "kos.h"
#include "kos/keyboard.h"
#include "kos/gfx.h"
#include "kos/ui.h"

enum { MARK = 1, QUIT };
static const struct ui_item items[] = {{"Mark", MARK, 0}, {"Quit", QUIT, 0}};
static const struct ui_heading bar[] = {{0, items, 4, 36, 48, 2}};
static const struct gfx_text_style ink = {UI_BLACK, UI_WHITE, 0, GFX_FONT_6X8};

/** Own the keyboard and VIDEO in order. Unwind only successful bindings.
 *
 * Implementation walkthrough:
 * 1. Acquire keyboard and VIDEO, establish G6, then draw a closed bar.
 * 2. Decode one key at a time and toggle the mark once per command.
 * 3. Release VIDEO before dropping the only input handle.
 */
int main(void)
{
    static struct ui_menu menu;
    static struct ui_event event;
    int keyboard = keyboard_open();
    int rc, command;
    /* Phase 1. The display stays blank until the menu and hint are ready. */
    if (keyboard < 0) return keyboard;
    ui_keys_begin(keyboard);
    rc = gfx_open();
    if (!rc) {
        rc = gfx_set_mode(GFX_MODE_512x212_16);
        if (!rc) rc = ui_palette();
        if (!rc) rc = gfx_fill_rect(0, 11, 512, 201, UI_WHITE, GFX_OP_COPY);
        if (!rc) rc = ui_bar(&menu, bar, 1);
        if (!rc) rc = gfx_text(42, 92, "Keyboard: M menu, arrows, Enter, Esc. Mark toggles the box.", &ink);
        if (!rc) rc = gfx_wait();
        if (!rc) rc = gfx_display_enable(1);
        /* Phase 2. Deliver only complete keys to the shared tracker. */
        while (!rc) {
            event.key = ui_key_poll();
            if (event.key < 0) { rc = event.key; break; }
            if (!event.key) { rc = ui_key_wait(0); continue; }
            command = ui_menu_event(&menu, &event, 0);
            if (command < 0) rc = command;
            if (command == QUIT || (!command && event.key == KEY_ESC)) break;
            if (command == MARK) rc = gfx_fill_rect(236, 112, 40, 20, UI_WHITE, GFX_OP_XOR);
        }
        /* Phase 3. Closing waits for any outstanding drawing. */
        gfx_close();
    }
    (void)keyboard_close(keyboard);
    return rc;
}
