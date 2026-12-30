/** Pictures and the pointer in the terminal. Most programs use neither. */
#include "gfx_internal.h"
#include "../../../../con/terminal.h"
#include "gfx_console.h"
#include "kos/screen.h"

/** Set the mouse slot, or hide it with negative x. */
int screen_pointer(int x, int y)
{
    if (x >= 510 || y < 0 || y >= 208) return -KOS_EINVAL;
    pointer_visible = x >= 0;
    pointer_x = pointer_visible ? x >> 1 : 0;
    pointer_y = pointer_visible ? y : 0;
    screen_sync();
    return 0;
}

/** The console's blue, white and grey in the palette of the desktop. The
 * other colours have no counterpart there. */
static uint8_t shade(uint8_t c)
{
    return c == 4u ? KOS_SCREEN_PAPER : c == 15u ? KOS_SCREEN_INK : c == 14u ? 2u : c;
}

/** Write a checked aligned G6 row within the circular bitmap. */
void screen_row(uint16_t x, uint8_t y, const uint8_t *data, uint8_t n)
{
    y += screen_origin;
    gfx_v9958_io_set_vram(y >> 6, ((uint16_t)y << 8) | (x >> 1));
    if (con_below) {
        uint8_t pair;
        for (; n; --n) {
            pair = *data++;
            pair = shade(pair >> 4) << 4 | shade(pair & 15u);
            gfx_v9958_io_stream_vram(&pair, 1);
        }
        return;
    }
    gfx_v9958_io_stream_vram(data, n);
}
