/** The clipboard: one text that all programs share.
 *
 * KView publishes the page and keeps it until the desktop ends, so a text
 * outlives the program that copied it. Reading and writing need no
 * connection to KView. A program with the whole screen can use them, too.
 * The fields of KView use the same text by themselves.
 *
 * The text is CP850. Lines are separated by \n, without \r. Expect any other
 * byte as well: every program can write here.
 *
 * One call takes about 15 ms, however short the text. Collect a few hundred
 * characters for each. */
#ifndef KOS_SDK_CLIP_H
#define KOS_SDK_CLIP_H

#include "kos/types.h"
#include "kos/errno.h"

/* --- The page. length is written last ------------------------------------- */
#define CLIP_NAME "KVCLIP"
#define CLIP_TEXT 16u /* place of the text */
#define CLIP_MOST (8192u - CLIP_TEXT)
struct clip_header {
	char signature[4]; /* KC01 */
	uint16_t length;
	uint8_t reserved[10];
};
#if defined(__SDCC)
_Static_assert(sizeof(struct clip_header) == CLIP_TEXT, "clipboard header");
#endif

/** Number of characters, zero if it is empty, -KOS_ENOENT without a desktop. */
int clip_length(void);

/** Replace the text with from = 0. Add to it with from = its length so far,
 * so that a long text can come in pieces. Return zero or a negative error:
 * -KOS_ENOENT without a desktop, -KOS_ENOSPC for more than CLIP_MOST
 * characters, which changes nothing, or -KOS_ESTALE if from is not the
 * length, because another program has copied in between. */
int clip_write(uint16_t from, const void *text, uint16_t length);

/** Copy at most room characters from the place from on, without a zero.
 * Return their number, zero at the end, or a negative error. */
int clip_read(uint16_t from, void *text, uint16_t room);

#endif
