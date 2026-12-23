/** Private state for the foreground decoder of standard input. */
#ifndef KOS_KEY_INTERNAL_H
#define KOS_KEY_INTERNAL_H

#include "kos/key.h"

#define KEY_STATE_NORMAL 0u
#define KEY_STATE_CSI 1u
#define KEY_STATE_SS3 2u
#define KEY_SEQUENCE_MAX 8u

/**
 * The decoder owns one zero-initialized instance per executable. Only
 * inspect or transfer it between calls, with a single foreground reader.
 * A ready key takes precedence over replay, then the inherited stream.
 * The two lengths bound live array prefixes. Bytes outside them are stale.
 * Replay resumes at replay_at <= replay_length <= 8 and is decoded again.
 *
 * At rest NORMAL has length zero. CSI holds '[' and up to six digits.
 * SS3 holds just 'O'. A complete or rejected key returns to NORMAL.
 * ready_valid is 0 or 1 and agrees with ready != KEY_NONE. Only public key
 * codes are valid. A staged ESC may coexist with unread replay bytes.
 *
 * This object is private, not a wire format. An interactive handoff must
 * check route, decoder version, ownership, tags, lengths and live bytes
 * before replacing any field. Commit staged and partial input together,
 * once. A failed launch leaves the original owner and state intact.
 * The device queue, channel handles and serial rescue state stay separate.
 */
struct key_decoder {
	key_code_t ready;
	uint8_t ready_valid;
	uint8_t state;
	uint8_t length;
	uint8_t sequence[KEY_SEQUENCE_MAX];
	uint8_t replay_length;
	uint8_t replay_at;
	uint8_t replay[KEY_SEQUENCE_MAX];
};

extern struct key_decoder decoder;

#if defined(__SDCC)
_Static_assert(sizeof(struct key_decoder) == 23, "private decoder size");
#endif

#endif
