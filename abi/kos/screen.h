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
#define KOS_SCREEN_SIZE 0x40u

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
	uint8_t smooth;    /* always 1, only the first builds of SDK 0.7.0 read it */
	struct kos_pid desktop;
	struct kvideo_direct_info video;
	uint8_t away;      /* a program needs the whole display */
	uint8_t app;       /* KOS_APP_*, what the program in front uses */
	uint8_t news;      /* app has changed, 2: and its menus. KView clears it */
	uint8_t call;      /* open the menu. KView clears it */
	struct kos_pid owner; /* the program that app is about */
	uint8_t event;     /* KOS_APP_*, or zero after the program has read it */
	uint8_t col, row, buttons, pressed, released;
	int8_t wheel;
	uint8_t kept;      /* the text from before away is on the display again */
	uint8_t begun;     /* a program has begun to draw, until then the pointer waits */
};

/** Notifies KView after a change of away, news or call. It answers away with
 * place. */
#define KOS_SCREEN_WAKE 0x80u

/** Uses of a program. While PAUSED is set none of its menu items can be chosen. */
#define KOS_APP_MENUS  1u
#define KOS_APP_MOUSE  2u
#define KOS_APP_MOTION 4u
#define KOS_APP_PAUSED 8u
/** Events. A command stands in col and row, low byte first. The others are in
 * the order of kos/mouse.h's changes, with the place of the pointer in cells. */
#define KOS_APP_PRESS   1u
#define KOS_APP_RELEASE 2u
#define KOS_APP_WHEEL   3u
#define KOS_APP_MOVE    4u
#define KOS_APP_COMMAND 5u

/** Shared page of the terminal session. From byte 128 it holds the menus of the
 * program in front: their length and a block as for kv_menu. */
#define KOS_SCREEN_PAGE  "KOS.TERM"
#define KOS_SCREEN_MENUS 128u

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
