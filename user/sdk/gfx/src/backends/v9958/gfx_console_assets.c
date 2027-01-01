/** Constants of the terminal backend. They are passed by address, so the
 * linker keeps this module in permanent memory. */
#include "gfx_console.h"
#include "kos/screen.h"

/** Ends the table of sprites. */
const uint8_t screen_sat_end = 0xd8u;
/**
 * Palette entries 0..15, encoded as (R<<4)|B then G. Index 0 black, 4 blue, 15
 * white; the console renderer uses those.
 */
const uint8_t screen_palette[32] = {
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
const uint8_t screen_sprite_patterns[24] = {
	0xE0u, 0xE0u, 0xE0u, 0xE0u, 0xE0u, 0xE0u, 0xE0u, 0xE0u,
	0x80u, 0xC0u, 0xE0u, 0xF0u, 0xF8u, 0xE0u, 0xB0u, 0x18u,
	0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u
};
/**
 * Immutable 32-byte sprite-color asset:16 lines each for cursor/pointer;
 * uploaded at display reset.
 */
const uint8_t screen_sprite_colors[32] = {
	0x0Bu, 0x0Bu, 0x0Bu, 0x0Bu, 0x0Bu, 0x0Bu, 0x0Bu, 0x0Bu,
	0x0Bu, 0x0Bu, 0x0Bu, 0x0Bu, 0x0Bu, 0x0Bu, 0x0Bu, 0x0Bu,
	0x0Fu, 0x0Fu, 0x0Fu, 0x0Fu, 0x0Fu, 0x0Fu, 0x0Fu, 0x0Fu,
	0x0Fu, 0x0Fu, 0x0Fu, 0x0Fu, 0x0Fu, 0x0Fu, 0x0Fu, 0x0Fu
};
/** A text cell in the left half of a 16 x 16 pattern, then its colours. */
const uint8_t screen_below_assets[48] = {
	0xE0u, 0xE0u, 0xE0u, 0xE0u, 0xE0u, 0xE0u, 0xE0u, 0xE0u,
	0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u,
	0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u,
	KOS_SCREEN_INK, KOS_SCREEN_INK, KOS_SCREEN_INK, KOS_SCREEN_INK,
	KOS_SCREEN_INK, KOS_SCREEN_INK, KOS_SCREEN_INK, KOS_SCREEN_INK,
	KOS_SCREEN_INK, KOS_SCREEN_INK, KOS_SCREEN_INK, KOS_SCREEN_INK,
	KOS_SCREEN_INK, KOS_SCREEN_INK, KOS_SCREEN_INK, KOS_SCREEN_INK
};
