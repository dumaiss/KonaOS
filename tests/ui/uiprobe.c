#include "kos.h"
#include "kos/gfx.h"
#include "kos/ui.h"

static const struct gfx_rgb content[] = {
    {32,0,0},{64,0,0},{96,0,0},{128,0,0},{160,0,0},{192,0,0},
    {224,0,0},{0,32,0},{0,64,0},{0,96,0},{0,128,0}
};
static const struct ui_rect huge = {-32768, -32768, 32766, 32767};
static const struct ui_rect clip = {-4, 8, 14, 16};
static const struct ui_rect empty = {14, 8, 18, 16};
static const struct ui_rect odd = {3, 0, 4, 5};

int main(void)
{
    struct ui_rect a;
    int rc = gfx_open();
    rc |= gfx_set_mode(GFX_MODE_512x212_16);
    rc |= gfx_set_palette(4, 11, content);
    rc |= ui_palette();
    rc |= gfx_clear(1);
    rc |= ui_fill(&huge, &clip, 3);
    rc |= ui_fill(&clip, &empty, 0);
    if (ui_intersect(&a, &clip, &huge) != 1 ||
        ui_intersect(&a, &huge, &a) != 1 ||
        a.left != -4 || a.top != 8 || a.right != 14 || a.bottom != 16 ||
        ui_intersect(0, &clip, &clip) != -KOS_EINVAL ||
        ui_fill(&clip, &odd, 1) != -KOS_EINVAL ||
        ui_fill(&odd, &clip, 1) != -KOS_EINVAL ||
        ui_fill(&clip, &huge, 4) != -KOS_EINVAL ||
        ui_fill(0, &huge, 0) != -KOS_EINVAL) rc = -1;
    rc |= gfx_wait();
    rc |= gfx_display_enable(1);
    gfx_timing_mark();
    (void)getchar();
    gfx_close();
    printf("uiprobe %d\r\n", rc);
    return rc;
}
