/** Ordered graphics in the current local terminal. */
#include "con_internal.h"
#include "../con/terminal.h"
#include "kos/screen_lock.h"

/** Require a live foreground drawing session before any native access. */
static int ready(void)
{
    int rc = console_flush();
    if (rc < 0) return rc;
    if (con_type(kos_stdout_channel()) != KOS_TYPE_VIDEO) return -KOS_ENOTSUP;
    return console_start();
}

/** Use the backend's second sprite, independent of mouse reports. */
int console_pointer(int x, int y)
{
    int rc = ready();
    if (rc < 0) return rc;
    /* The pointer belongs to the desktop. */
    return con_below ? 0 : screen_pointer(x, y);
}

/** A complete packed row is indivisible and never exceeds the bounded stage. */
int console_bitmap(uint16_t x, uint8_t y, const uint8_t *pixels, uint8_t bytes)
{
    int rc;
    if (!bytes || bytes > sizeof con_stage || !CON_RANGE(pixels, bytes) ||
        (x & 1) || x > 512u - 2u * bytes || y >= 8u * con_grid()) return -KOS_EINVAL;
    rc = ready();
    if (rc < 0) return rc;
    if (con_below) kos_screen_take();
    screen_row(x, y, con_visible(pixels, bytes), bytes);
    if (con_below) kos_screen_give();
    return 0;
}
