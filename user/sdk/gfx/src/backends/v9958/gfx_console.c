/** Full-screen G6 terminal backend. The drawing lease excludes other VDP
 * clients and the foreground never subscribes to frame interrupts. R15 stays
 * on S#2 and the provider establishes hardware WAIT before admission. */
#include "gfx_internal.h"
#include "../../../../con/terminal.h"

uint8_t screen_origin;
static uint8_t pointer_x, pointer_y, pointer_visible;
/* Two hardware entries. An invalid pattern forces a write on reattach. */
static uint8_t sat[2][4];
/* Assembly-private emitter arguments. The foreground lease is exclusive. */
extern uint16_t gfx_e_x, gfx_e_y;
extern const uint8_t *gfx_e_ptr;
extern uint8_t gfx_e_n, gfx_e_fg, gfx_e_bg, gfx_e_font;
void gfx_opaque(void);
/**
 * Palette entries 0..15, encoded as (R<<4)|B then G. Index 0 black, 4 blue, 15
 * white; the console renderer uses those.
 */
static const uint8_t palette[32] = {
	0x00u, 0x00u, 0x11u, 0x01u, 0x00u, 0x06u, 0x00u, 0x07u,
	0x05u, 0x00u, 0x07u, 0x03u, 0x50u, 0x00u, 0x06u, 0x06u,
	0x70u, 0x00u, 0x73u, 0x03u, 0x70u, 0x07u, 0x74u, 0x07u,
	0x00u, 0x05u, 0x67u, 0x00u, 0x55u, 0x05u, 0x77u, 0x07u
};

/**
 * Sprite assets and the console's colour pairs: two pixels of a font row (the
 * left one in the high bit) to one GRAPHIC 6 byte, normal (white on blue) and
 * reverse. The patterns are the cursor (the six-pixel top bar of a text cell),
 * the pointer (an arrow, hot spot at its top-left pixel) and the blank pattern
 * of a hidden slot; the colours are slot 0's (yellow) and slot 1's (white).
 */
static const uint8_t sprite_patterns[24] = {
	0xE0u, 0xE0u, 0xE0u, 0xE0u, 0xE0u, 0xE0u, 0xE0u, 0xE0u,
	0x80u, 0xC0u, 0xE0u, 0xF0u, 0xF8u, 0xE0u, 0xB0u, 0x18u,
	0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u
};
/**
 * Immutable 32-byte sprite-color asset:16 lines each for cursor/pointer;
 * uploaded at display reset.
 */
static const uint8_t sprite_colors[32] = {
	0x0Bu, 0x0Bu, 0x0Bu, 0x0Bu, 0x0Bu, 0x0Bu, 0x0Bu, 0x0Bu,
	0x0Bu, 0x0Bu, 0x0Bu, 0x0Bu, 0x0Bu, 0x0Bu, 0x0Bu, 0x0Bu,
	0x0Fu, 0x0Fu, 0x0Fu, 0x0Fu, 0x0Fu, 0x0Fu, 0x0Fu, 0x0Fu,
	0x0Fu, 0x0Fu, 0x0Fu, 0x0Fu, 0x0Fu, 0x0Fu, 0x0Fu, 0x0Fu
};
/** Write a bounded upper-page sprite asset with native WAIT. */
static void sprite(uint16_t at, const uint8_t *src, uint8_t count)
{
    gfx_v9958_io_set_vram(7u, at);
    gfx_v9958_io_stream_vram(src, count);
}

/** Slot zero is the cursor, one the mouse, two the terminator. Avoid
 * accidentally terminating evaluation when an active Y equals D8h. */
static void slot(uint16_t at, uint8_t x, uint8_t y, uint8_t pattern)
{
    uint8_t *entry = sat[at == 0xf200u ? 0 : 1];
    y += screen_origin - 1u;
    if (pattern == 2u) x = y = 0;
    else if (y == 0xd8u) --y;
    if (entry[0] == y && entry[1] == x && entry[2] == pattern) return;
    entry[0] = y;
    entry[1] = x;
    entry[2] = pattern;
    entry[3] = 0;
    sprite(at, entry, 4);
}

/** Update changed sprite slots and re-enable the visible sprites. */
void screen_sync(void)
{
    slot(0xf200u, term.text_col * 3u, term.text_row * 8u, term.cursor_visible ? 0u : 2u);
    slot(0xf204u, pointer_x, pointer_y, pointer_visible ? 1u : 2u);
    gfx_v9958_io_reg(term.cursor_visible || pointer_visible ? 8u : 10u, 8u);
}

/** Reset the circular page, retaining the requested background. */
void screen_clear(void)
{
    screen_origin = 0u;
    gfx_v9958_io_reg(252u, 23u);
    (void)gfx_fill_rect(0, 0, 512, 256, term.current_attr ? 15 : 4, GFX_OP_COPY);
    gfx_v9958_io_wait_command();
}

/**
 * Establish G6 with the screen blanked. Program palette, bitmap, sprite
 * tables and the display offset before enabling the screen. No frame IRQ.
 */
void screen_init(void)
{
    static const uint8_t end = 0xd8u;
    uint8_t i;
    sat[0][2] = sat[1][2] = 0xffu;
    pointer_visible = pointer_x = pointer_y = 0;
    (void)gfx_set_mode(GFX_MODE_512x212_16);
    gfx_v9958_io_reg(0xe4, 5);
    gfx_v9958_io_reg(0x3f, 6);
    gfx_v9958_io_reg(4, 7);
    gfx_v9958_io_reg(0x88, 9);
    gfx_v9958_io_reg(3, 11);
    gfx_v9958_io_reg(0, 16);
    for (i = 0; i != sizeof palette; ++i) gfx_v9958_io_palette_byte(palette[i]);
    screen_clear();
    sprite(0xf800u, sprite_patterns, sizeof sprite_patterns);
    sprite(0xf000u, sprite_colors, sizeof sprite_colors);
    sprite(0xf208u, &end, 1);
    screen_sync();
    (void)gfx_display_enable(1);
}

/** A cell row cannot straddle the 256-line page boundary. */
static uint8_t row_y(uint8_t row)
{
    return screen_origin + row * 8u;
}

/** Borrow one visible printable span through the direct libGFX emitter. */
void screen_text(const uint8_t *bytes, uint8_t length)
{
    gfx_e_x = term.text_col * 6u;
    gfx_e_y = row_y(term.text_row);
    gfx_e_ptr = bytes;
    gfx_e_n = length;
    gfx_e_fg = term.current_attr ? 4u : 15u;
    gfx_e_bg = term.current_attr ? 15u : 4u;
    gfx_e_font = GFX_FONT_6X8;
    gfx_opaque();
    gfx_e_ptr = 0;
}

/** XOR the two terminal palette indices without changing the rendition. */
void screen_invert(uint8_t col, uint8_t row, uint8_t width)
{
    (void)gfx_fill_rect(col * 6u, row_y(row), width * 6u, 8u, 11u, GFX_OP_XOR);
}

/** Split a fill at the end of the 64 KiB circular page. */
void screen_fill_cells(uint8_t col, uint8_t row, uint8_t width, uint8_t height)
{
    uint8_t y = row_y(row);
    uint8_t h = height * 8u;
    uint8_t bg = term.current_attr ? 15u : 4u;
    /* A nonzero first line leaves 8..248 lines before wrapping. The
     * serialized backend retains the rectangle across the first command. */
    static uint16_t left, pixels;
    left = col * 6u;
    pixels = width * 6u;
    if (y && h > (uint8_t)-y) {
        (void)gfx_fill_rect(left, y, pixels, (uint8_t)-y, bg, GFX_OP_COPY);
        h += y;
        y = 0;
    }
    (void)gfx_fill_rect(left, y, pixels, h, bg, GFX_OP_COPY);
}

/** Copy complete cell rows in the requested overlap-safe order. */
void screen_copy_rows(uint8_t src, uint8_t dst, uint8_t count, uint8_t bottom_up)
{
    if (bottom_up) { src += count - 1u; dst += count - 1u; }
    while (count--) {
        (void)gfx_copy_rect(0, row_y(src), 0, row_y(dst), 510u, 8u);
        src += bottom_up ? -1 : 1;
        dst += bottom_up ? -1 : 1;
    }
}

/**
 * Move the circular origin, repair fixed rows before clearing the newly
 * exposed margin, then commit R23 only after the commands complete.
 */
void screen_scroll(uint8_t top, uint8_t height, uint8_t direction, uint8_t attr)
{
    uint8_t after = top + height;
    uint8_t below = TERM_ROWS - after;
    uint8_t margin;
    /* Preserve the two fixed regions in the direction of safe overlap. */
    if (direction == KCONSOLE_SCROLL_UP) {
        screen_origin += 8u;
        if (top) screen_copy_rows(255u, 0, top, 1);
        if (below) screen_copy_rows(after - 1u, after, below, 1);
    } else {
        screen_origin -= 8u;
        if (top) screen_copy_rows(1, 0, top, 0);
        if (below) screen_copy_rows(after + 1u, after, below, 0);
    }
    /* The top four lines may have held the source of a fixed menu. */
    /* An eight-line cell row is aligned, so this fill never wraps. */
    (void)gfx_fill_rect(0, row_y(direction ? top : after - 1u),
                        TERM_COLUMNS * 6u, 8, attr ? 15u : 4u, GFX_OP_COPY);
    margin = screen_origin - 4u;
    (void)gfx_fill_rect(0, margin, 512, 4, 4, GFX_OP_COPY);
    gfx_v9958_io_wait_command();
    gfx_v9958_io_reg(margin, 23);
}

/** Restore only local mode metadata and the suspended sprite positions.
 * A verified epoch and the issuing process's live drawing row are required. */
void screen_resume(void)
{
    sat[0][2] = sat[1][2] = 0xffu;
    gfx_state.mode_set = gfx_draw_ready = gfx_draw_shape = 1u;
    gfx_state.mode = gfx_draw_mode = GFX_MODE_512x212_16;
    gfx_state.width = gfx_draw_width = 512;
    gfx_state.height = 212;
    gfx_state.bpp = 4;
    gfx_state.shown_page = 0;
    screen_sync();
}

/** Stop transient sprite display before a checked yield. Retain private
 * pointer coordinates for the suspended owner, never for its child. */
void screen_suspend(void)
{
    gfx_v9958_io_wait_command();
    gfx_v9958_io_reg(10u, 8u);
}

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

/** Write a checked aligned G6 row within the circular bitmap. */
void screen_row(uint16_t x, uint8_t y, const uint8_t *data, uint8_t n)
{
    y += screen_origin;
    gfx_v9958_io_set_vram(y >> 6, ((uint16_t)y << 8) | (x >> 1));
    gfx_v9958_io_stream_vram(data, n);
}
