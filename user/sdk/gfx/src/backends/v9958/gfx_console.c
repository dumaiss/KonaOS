/** Full-screen G6 terminal backend. The drawing lease excludes other VDP
 * clients and the foreground never subscribes to frame interrupts. R15 stays
 * on S#2 and the provider establishes hardware WAIT before admission. */
#include "gfx_internal.h"
#include "../../../../con/terminal.h"
#include "kos/screen_lock.h"
#include "gfx_console.h"

/* Two hardware entries. An invalid pattern forces a write on reattach. */
static uint8_t sat[2][4];
/* Assembly-private emitter arguments. The foreground lease is exclusive. */
extern uint16_t gfx_e_x, gfx_e_y;
extern const uint8_t *gfx_e_ptr;
extern uint8_t gfx_e_n, gfx_e_fg, gfx_e_bg, gfx_e_font;
void gfx_opaque(void);

/** Write a bounded upper-page sprite asset with native WAIT. */
void screen_sprite(uint16_t at, const uint8_t *src, uint8_t count)
{
    gfx_v9958_io_set_vram(7u, at);
    gfx_v9958_io_stream_vram(src, count);
}

/** Slot zero is the cursor, one the mouse, two the terminator. Avoid
 * accidentally terminating evaluation when an active Y equals D8h. */
static void slot(uint16_t at, uint8_t x, uint8_t y, uint8_t pattern)
{
    uint8_t *entry = sat[at == 0xf204u];
    y += screen_origin - 1u;
    if (pattern == 2u) x = y = 0;
    else if (pattern == BELOW_HIDDEN) y = 0xd8u;
    else if (y == 0xd8u) --y;
    if (entry[0] == y && entry[1] == x && entry[2] == pattern) return;
    entry[0] = y;
    entry[1] = x;
    entry[2] = pattern;
    entry[3] = 0;
    screen_sprite(at, entry, 4);
}

/** Update changed sprite slots and re-enable the visible sprites. */
void screen_sync(void)
{
    uint8_t x = term.text_col * 3u, y = term.text_row * 8u;
    if (con_below) {
        slot(BELOW_SAT, x, y, term.cursor_visible ? BELOW_PATTERN : BELOW_HIDDEN);
        return;
    }
    slot(0xf200u, x, y, term.cursor_visible ? 0u : 2u);
    slot(0xf204u, pointer_x, pointer_y, pointer_visible ? 1u : 2u);
    gfx_v9958_io_reg(term.cursor_visible || pointer_visible ? 8u : 10u, 8u);
}

/** Fill lines that can wrap around the end of the page. */
void screen_area(uint16_t x, uint16_t w, uint8_t y, uint8_t h, uint8_t colour)
{
    uint8_t n;
    while (h) {
        n = -y;
        if (!n || n > h) n = h;
        (void)gfx_fill_rect(x, y, w, n, colour, GFX_OP_COPY);
        y += n;
        h -= n;
    }
}

static uint8_t background(void)
{
    return term.current_attr ? ink : paper;
}

/** Reset the circular page, retaining the requested background. */
void screen_clear(void)
{
    if (!con_below) {
        screen_origin = 0u;
        gfx_v9958_io_reg(252u, 23u);
        screen_area(0, 512, 200, 56, background());
    }
    screen_area(0, 512, screen_origin, 200, background());
    gfx_v9958_io_wait_command();
}

/**
 * Establish G6 with the screen blanked. Program palette, bitmap, sprite
 * tables and the display offset before enabling the screen. No frame IRQ.
 */
void screen_init(void)
{
    uint8_t i;
    sat[0][2] = sat[1][2] = 0xffu;
    if (con_below) {
        screen_origin = KOS_SCREEN->origin;
        screen_clear();
        screen_sync();
        return;
    }
    ink = 15u;
    paper = 4u;
    pointer_visible = pointer_x = pointer_y = 0;
    (void)gfx_set_mode(GFX_MODE_512x212_16);
    gfx_v9958_io_reg(0xe4, 5);
    gfx_v9958_io_reg(0x3f, 6);
    gfx_v9958_io_reg(4, 7);
    gfx_v9958_io_reg(0x88, 9);
    gfx_v9958_io_reg(3, 11);
    gfx_v9958_io_reg(0, 16);
    for (i = 0; i != 32u; ++i) gfx_v9958_io_palette_byte(screen_palette[i]);
    screen_clear();
    screen_sprite(0xf800u, screen_sprite_patterns, 24);
    screen_sprite(0xf000u, screen_sprite_colors, 32);
    screen_sprite(0xf208u, &screen_sat_end, 1);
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
    gfx_e_fg = term.current_attr ? paper : ink;
    gfx_e_bg = term.current_attr ? ink : paper;
    gfx_e_font = GFX_FONT_6X8;
    gfx_opaque();
    gfx_e_ptr = 0;
}

/** XOR the two terminal palette indices without changing the rendition. */
void screen_invert(uint8_t col, uint8_t row, uint8_t width)
{
    (void)gfx_fill_rect(col * 6u, row_y(row), width * 6u, 8u, ink ^ paper, GFX_OP_XOR);
}

void screen_fill_cells(uint8_t col, uint8_t row, uint8_t width, uint8_t height)
{
    screen_area(col * 6u, width * 6u, row_y(row), height * 8u, background());
}

/** Copy complete cell rows in the requested overlap-safe order. */
void screen_copy_rows(uint8_t src, uint8_t dst, uint8_t count, uint8_t bottom_up)
{
    if (bottom_up) { src += count - 1u; dst += count - 1u; }
    while (count--) {
        (void)gfx_copy_rect(0, row_y(src), 0, row_y(dst), 512u, 8u);
        src += bottom_up ? -1 : 1;
        dst += bottom_up ? -1 : 1;
    }
}

static void clear_row(uint8_t row, uint8_t attr)
{
    screen_area(0, 512, row_y(row), 8, attr ? ink : paper);
}

/**
 * Move the display through the page by one row.
 *
 * Implementation walkthrough:
 * 1. Below the bar KView may want the screen first, for its pointer or a
 *    menu. Repair the fixed rows below the region, then clear the new row.
 *    At the end of the screen it is still hidden and can be cleared at any
 *    time.
 * 2. The bar's new place is still visible as text. Change it right after the
 *    beam has passed, then there is nearly a whole frame of time. Scrolling
 *    up the bar lands on the old row 0, scrolling down the new row 0 lands
 *    on the old bar, so the order differs. Without a bar the four lines
 *    above the text have to be clean.
 * 3. Move the display, below the bar while the beam is outside of it.
 */
void screen_scroll(uint8_t top, uint8_t height, uint8_t direction, uint8_t attr)
{
    uint8_t after = top + height;
    uint8_t under = TERM_ROWS - after;
    uint8_t smooth = con_below && KOS_SCREEN->smooth;
    uint8_t up = direction == KCONSOLE_SCROLL_UP;
    uint8_t early = up && !top;
    uint8_t old, start;
    /* Phase 1. */
    if (con_below && KOS_SCREEN->want) {
        gfx_v9958_io_wait_command();
        kos_screen_give();
        kos_screen_take();
    }
    old = screen_origin;
    screen_origin += up ? 8u : -8u;
    if (under) screen_copy_rows(up ? after - 1u : after + 1u, after, under, up);
    if (early) clear_row(after - 1u, attr);
    /* Phase 2. */
    start = screen_origin - (con_below ? KOS_SCREEN_BAR : 4u);
    gfx_v9958_io_wait_command();
    if (smooth) gfx_v9958_io_wait_display();
    if (con_below && !up) screen_move_bar(old - KOS_SCREEN_BAR, start, 0);
    if (top) screen_copy_rows(up ? 255u : 1u, 0, top, up);
    if (!early) clear_row(up ? after - 1u : top, attr);
    if (!con_below) screen_area(0, 512, start, 4, paper);
    else if (up) screen_move_bar(old - KOS_SCREEN_BAR, start, 1);
    gfx_v9958_io_wait_command();
    /* Phase 3. */
    if (smooth) gfx_v9958_io_wait_retrace();
    gfx_v9958_io_reg(start, 23);
    if (con_below) {
        screen_move_pointer();
        screen_sync();
        KOS_SCREEN->origin = screen_origin;
    }
}

/** Restore only local mode metadata and the suspended sprite positions.
 * A verified epoch and the issuing process's live drawing row are required. */
void screen_resume(void)
{
    sat[0][2] = sat[1][2] = 0xffu;
    if (con_below) {
        screen_origin = KOS_SCREEN->origin;
        screen_sync();
        return;
    }
    ink = 15u;
    paper = 4u;
    screen_known_mode();
    screen_sync();
}

void screen_known_mode(void)
{
    gfx_state.mode_set = gfx_draw_ready = gfx_draw_shape = 1u;
    gfx_state.mode = gfx_draw_mode = GFX_MODE_512x212_16;
    gfx_state.width = gfx_draw_width = 512;
    gfx_state.height = 212;
    gfx_state.bpp = 4;
    gfx_state.shown_page = 0;
}

/** Stop transient sprite display before a checked yield. Retain private
 * pointer coordinates for the suspended owner, never for its child. */
void screen_suspend(void)
{
    gfx_v9958_io_wait_command();
    if (con_below) {
        slot(BELOW_SAT, 0, 0, BELOW_HIDDEN);
        return;
    }
    gfx_v9958_io_reg(10u, 8u);
}

/** Without VIDEO of its own the session starts from the published record. */
void screen_lend(uint8_t open)
{
    if (open) {
        gfx_state.info = *(const struct kvideo_direct_info *)&KOS_SCREEN->video;
        gfx_state.backend = gfx_state.info.backend;
        gfx_state.caps = gfx_state.info.flags;
        v9958_load_ports(&gfx_state.info);
        screen_known_mode();
    }
    gfx_upload_active = gfx_batch_depth = gfx_batch_count = 0u;
    gfx_draw_open = gfx_draw_ready = gfx_draw_shape = open;
}
