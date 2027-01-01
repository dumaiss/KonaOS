/* KonaOS libgfx: the pointer's setup (docs/gfx-sdk.md).
 *
 * The tables' install and the shape, in C over the port layer; the
 * show, the move and the hide are assembly from the entry point to the
 * port (backends/v9958/gfx_pointer.asm).  The shape is a RAM copy, so
 * it outlasts a mode set: the install after it uploads the copy.
 */

#include "kos.h"

#include "kos/gfx.h"
#include "gfx_internal.h"

/* The default arrow, white: the left eight columns' sixteen rows, then
 * the right eight's (sprite mode 2's 16x16 pattern order); the hot
 * spot is its top-left pixel. */
/**
 * Immutable default 32-byte sprite pattern, left eight columns then right
 * eight columns.
 */
static const uint8_t gfx_pointer_arrow[GFX_POINTER_BYTES] = {
	0x80u, 0xC0u, 0xE0u, 0xF0u, 0xF8u, 0xFCu, 0xFEu, 0xFFu,
	0xFFu, 0xFFu, 0xFCu, 0xEEu, 0xCEu, 0x87u, 0x07u, 0x03u,
	0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
	0x80u, 0xC0u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u
};
#define GFX_POINTER_DEFAULT_COLOR 0x0Fu

/** Process-owned shape. Zero selects the built-in arrow. Mode reset only
 * invalidates the hardware copy. */
static uint8_t planes;
static uint8_t colors[2];
static uint8_t patterns[2][GFX_POINTER_BYTES];

/** Upload one complete plane at a time. No source pointer escapes. */
static void upload(void)
{
    uint8_t rows[GFX_POINTER_LINES];
    uint8_t n = planes == 2 ? 2 : 1;
    uint8_t i;

    for (i = 0; i < n; ++i) {
        memset(rows, planes ? colors[i] : GFX_POINTER_DEFAULT_COLOR, sizeof rows);
        gfx_v9958_io_set_vram(GFX_POINTER_A16_A14,
                               GFX_POINTER_PATTERN_ADDR + i * GFX_POINTER_BYTES);
        gfx_v9958_io_stream_vram(planes ? (const uint8_t *)patterns[i] :
                                 gfx_pointer_arrow, GFX_POINTER_BYTES);
        gfx_v9958_io_set_vram(GFX_POINTER_A16_A14,
                               GFX_POINTER_COLOR_ADDR + i * GFX_POINTER_LINES);
        gfx_v9958_io_stream_vram(rows, sizeof rows);
    }
}

/**
 * Publish a complete sprite layout outside a streaming upload.
 *
 * Implementation walkthrough:
 * 1. Quiesce the engine. Establish hidden bases on first use or suppress
 *    scanout of a changing pair without losing the caller's SI setting.
 * 2. Replace the assets. If the number of planes changes, write both
 *    positions and the new terminator even if the next show will hit the
 *    coordinate cache. Otherwise the table stays: below the desktop's menu
 *    bar the entry after the pointer is the cursor of another program.
 * 3. Publish the installed plane count, consume dirty and restore visibility.
 */
void gfx_pointer_install(void)
{
    uint8_t sat[9];
    uint8_t first = !(gfx_pointer_flags & GFX_POINTER_INSTALLED);
    uint8_t pair = planes == 2;
    uint8_t same = pair == ((gfx_pointer_flags & GFX_POINTER_PAIR) != 0);
    uint8_t layout = first || !same;
    uint8_t suppress = (layout || pair) && (gfx_pointer_flags & GFX_POINTER_SHOWN);

    /* Phase 1. The first Y sentinel forces placement before enabling SI. */
    gfx_v9958_io_wait_command();
    if (first) {
        gfx_v9958_io_reg(GFX_V9958_R5_SPRITE_BASE, GFX_V9958_REG_R5);
        gfx_v9958_io_reg(GFX_V9958_R11_SPRITE_ATTR, GFX_V9958_REG_R11);
        gfx_v9958_io_reg(GFX_V9958_R6_SPRITE_PATTERN, GFX_V9958_REG_R6);
        gfx_pointer_sat[0] = GFX_SAT_TERMINATOR;
        gfx_pointer_sat[1] = 0;
    } else if (suppress) {
        gfx_v9958_io_reg(GFX_V9958_R8_64K_DRAM | GFX_V9958_R8_SPRITES_OFF,
                         GFX_V9958_REG_R8);
    }
    /* Phase 2. A change without a new plane count leaves the SAT untouched. */
    upload();
    if (layout) {
        sat[0] = gfx_pointer_sat[0];
        sat[1] = sat[5] = gfx_pointer_sat[1];
        sat[2] = sat[3] = sat[7] = 0;
        sat[4] = pair ? sat[0] : GFX_SAT_TERMINATOR;
        sat[6] = 4;
        sat[8] = GFX_SAT_TERMINATOR;
        gfx_v9958_io_set_vram(GFX_POINTER_A16_A14, GFX_POINTER_SAT_ADDR);
        gfx_v9958_io_stream_vram(sat, pair ? 9 : 5);
    }
    /* Phase 3. The retained and installed layouts now agree. */
    gfx_pointer_flags = (gfx_pointer_flags & GFX_POINTER_SHOWN) |
                        GFX_POINTER_INSTALLED | (pair ? GFX_POINTER_PAIR : 0);
    if (suppress) gfx_v9958_io_reg(GFX_V9958_R8_64K_DRAM, GFX_V9958_REG_R8);
}

/** First installation is always lazy. A stream owns the CPU address until
 * end, so only a later show or shape may reconcile installed assets. */
static void select_shape(uint8_t count)
{
    planes = count;
    if (gfx_pointer_flags & GFX_POINTER_INSTALLED) {
        if (gfx_upload_active) gfx_pointer_flags |= GFX_POINTER_DIRTY;
        else gfx_pointer_install();
    }
}

int gfx_pointer_shape(const uint8_t *pattern, uint8_t color)
{
    if (!gfx_draw_ready || color > GFX_POINTER_COLOR_MAX) return -KOS_EINVAL;
    memcpy(patterns[0], pattern ? pattern : gfx_pointer_arrow, GFX_POINTER_BYTES);
    colors[0] = color;
    select_shape(1);
    return 0;
}

int gfx_pointer_shape2(const uint8_t *front, uint8_t front_color,
                       const uint8_t *back, uint8_t back_color)
{
    if (!gfx_draw_ready || !front || !back || !front_color || !back_color ||
        front_color == back_color || front_color > GFX_POINTER_COLOR_MAX ||
        back_color > GFX_POINTER_COLOR_MAX) return -KOS_EINVAL;
    memcpy(patterns[0], front, GFX_POINTER_BYTES);
    memcpy(patterns[1], back, GFX_POINTER_BYTES);
    colors[0] = front_color;
    colors[1] = back_color;
    select_shape(2);
    return 0;
}
