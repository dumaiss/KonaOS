/** State that the parts of the terminal backend share. */
#ifndef GFX_CONSOLE_H
#define GFX_CONSOLE_H
#include "kos/types.h"

/** Line of the page with text row 0. */
extern uint8_t screen_origin;
extern uint8_t pointer_x, pointer_y, pointer_visible;
/** Palette of the console, or that of the desktop below its bar. */
extern uint8_t ink, paper;

/** The cursor below the bar, sprite 2. The desktop's pointer has sprites 0
 * and 1 with patterns 0 and 4. */
#define BELOW_SAT 0xf208u
#define BELOW_PATTERN 8u
/** The same pattern for the chip. Its sprite ends the table. */
#define BELOW_HIDDEN 9u

/** Assets of the console (gfx_console_assets.c). */
extern const uint8_t screen_palette[32], screen_sprite_patterns[24], screen_sprite_colors[32];
/** Cursor pattern and colours below the bar. */
extern const uint8_t screen_below_assets[48], screen_sat_end;

/** Write a bounded upper-page sprite asset with native WAIT. */
void screen_sprite(uint16_t at, const uint8_t *src, uint8_t count);
/** Fill lines that can wrap around the end of the page. */
void screen_area(uint16_t x, uint16_t w, uint8_t y, uint8_t h, uint8_t colour);
/** Set the graphics state to the terminal's mode without touching the chip. */
void screen_known_mode(void);
/** Open or close drawing with the ports that the desktop has published. */
void screen_lend(uint8_t open);
/** Draw the bar at line d, from the one at line s, 8 lines above or below. */
void screen_move_bar(uint8_t s, uint8_t d, uint8_t up);
/** The desktop's pointer stays where it is on the display. */
void screen_move_pointer(void);
void screen_before_scroll(uint8_t count, uint8_t up);
void screen_after_scroll(uint8_t first, uint8_t count, uint8_t up);

#endif
