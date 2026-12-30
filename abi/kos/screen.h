/**
 * The screen while text programs run below the desktop's menu bar
 * (docs/devices.md). KView draws the bar, its menus and the pointer, the
 * program in front draws the text. The place lies in common memory, which
 * every program can see at any time, so taking the lock is one instruction.
 * The kernel clears it at boot and does not use it.
 */

#ifndef KOS_SCREEN_ABI_H
#define KOS_SCREEN_ABI_H

#include "kos/types.h"
#include "kos/process.h"
#include "kos/kvideo.h"

#define KOS_SCREEN_BASE 0xEF40u
#define KOS_SCREEN_SIZE 0x30u

/**
 * Lines count in video memory page 0, modulo 256. The bar occupies the
 * twelve lines before origin and the 25 text rows the 200 lines from there.
 * The first line on the display is origin - 12.
 */
struct kos_screen {
	uint8_t lock;      /* 1 free, 0 taken: SRL (HL) takes it and sets carry */
	uint8_t want;      /* KView waits for the lock or has it */
	uint8_t place;     /* 1 while programs draw below the bar */
	uint8_t menu;      /* KView reads the keyboard */
	uint8_t origin;    /* line of text row 0, a multiple of 8 */
	uint8_t pointer;   /* line of the pointer on the display, 0 to 211 */
	uint8_t bar;       /* width of the drawn part of the bar, in pairs of pixels */
	uint8_t smooth;    /* scrolling follows the beam */
	struct kos_pid desktop;
	struct kvideo_direct_info video;
	uint8_t away;      /* a program needs the whole display */
};

/** Notifies KView after a change of away. It answers with place. */
#define KOS_SCREEN_WAKE 0x80u

#define KOS_SCREEN ((volatile struct kos_screen *)KOS_SCREEN_BASE)
#define KOS_SCREEN_BAR  12u
#define KOS_SCREEN_ROWS 25u
/** Palette of the desktop. */
#define KOS_SCREEN_INK   3u
#define KOS_SCREEN_PAPER 5u

#if defined(__SDCC)
_Static_assert(sizeof(struct kos_screen) <= KOS_SCREEN_SIZE, "screen place");
#endif

#endif /* KOS_SCREEN_ABI_H */
