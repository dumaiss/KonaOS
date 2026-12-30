/** The terminal below the desktop's menu bar, see kos/screen.h. A module of
 * its own, so that the linker can place it apart from the terminal. It also has
 * the rows that stay when others scroll. */
#include "gfx_internal.h"
#include "../../../../con/terminal.h"
#include "gfx_console.h"
#include "kos/screen.h"

/* Here, because the data of gfx_console may be private to its segment. */
uint8_t screen_origin, ink, paper;
uint8_t pointer_x, pointer_y, pointer_visible;

/** Draw the bar at line d, from the one at line s, 8 lines above or below. Its
 * parts lie on both sides of a multiple of 8, so none of them wraps. Copy
 * only what is drawn there, filling the rest is twice as fast. */
void screen_move_bar(uint8_t s, uint8_t d, uint8_t up)
{
    uint16_t w = KOS_SCREEN->bar << 1, rest = 512u - w;
    uint8_t part = up ? 4u : 0u, i;
    for (i = 2; i; --i, part ^= 4u)
        (void)gfx_copy_rect(0, (uint8_t)(s + part), 0, (uint8_t)(d + part), w, 4u + part);
    screen_area(w, rest, d, 10, KOS_SCREEN_INK);
    screen_area(w, rest, d + 10u, 1, 0);
    screen_area(w, rest, d + 11u, 1, KOS_SCREEN_PAPER);
}

/** Fixed rows below a scrolled region move in video memory. The last is often
 * a status line and must not blink. Scrolling up, its new place is still
 * hidden. Scrolling down, that is where the row above it stands, so save this
 * one in hidden lines. */
void screen_before_scroll(uint8_t count, uint8_t up)
{
    uint8_t last = con_rows - 1u;
    if (up) screen_copy_rows(last - 1u, last, 1, 0);
    else if (count > 1u) screen_copy_rows(last, last + 2u, 1, 0);
}

/** The other rows, from row first on, after the display has moved. */
void screen_after_scroll(uint8_t first, uint8_t count, uint8_t up)
{
    uint8_t last = con_rows - 1u;
    if (up) {
        screen_copy_rows(first - 1u, first, count - 1u, 1);
        return;
    }
    screen_copy_rows(last + 1u, last, 1, 0);
    if (count == 1u) return;
    screen_copy_rows(first + 1u, first, count - 2u, 0);
    screen_copy_rows(last + 2u, last - 1u, 1, 0);
}

/** The pointer stays where it is on the display. */
void screen_move_pointer(void)
{
    uint8_t y = screen_origin - KOS_SCREEN_BAR + KOS_SCREEN->pointer - 1u;
    if (y == 0xd8u) --y;
    screen_sprite(0xf200u, &y, 1);
    screen_sprite(0xf204u, &y, 1);
}

void screen_share(void)
{
    screen_lend(1);
    gfx_font_install();
    ink = KOS_SCREEN_INK;
    paper = KOS_SCREEN_PAPER;
    screen_sprite(0xf800u + 8u * BELOW_PATTERN, screen_below_assets, 32);
    screen_sprite(0xf020u, screen_below_assets + 32, 16);
    screen_sprite(BELOW_SAT + 4u, &screen_sat_end, 1);
}

void screen_unshare(void)
{
    screen_lend(0);
}

