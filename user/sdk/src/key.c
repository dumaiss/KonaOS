/**
 * key.c: SDK implementation/contracts. Public declarations own
 * caller-facing behavior; definitions document local state and ordering.
 */

#include "kos.h"
#include "kos/console.h"
#include "key_internal.h"

#ifdef KOS_UI_DIRECT
#include "kos/keyboard.h"
#include "kos/ui.h"

/* One private foreground reader. Never stage keys in the inherited
 * decoder transferred by the console, even if both archives are linked. */
static struct key_decoder ui_decoder;
#define decoder ui_decoder
static int ui_keyboard;
static uint8_t reads_left;
#endif


/**
 * Read one replay byte before consulting the selected route. Require writable
 * out; advance replay index only for replay, return 1/0/negative input
 * result. Parser state is shared.
 */
static int key_read(uint8_t *out)
{
	if (decoder.replay_at < decoder.replay_length) {
		*out = decoder.replay[decoder.replay_at];
		++decoder.replay_at;
		return 1;
	}
#ifdef KOS_UI_DIRECT
	/* Stop a NUL stream. Even the last allowed ESC gets its immediate
	 * lookahead, otherwise an available CSI would become a bare Escape. */
	int ch;
	if (!reads_left) return 0;
	--reads_left;
	ch = keyboard_getc(ui_keyboard);
	if (ch == -KOS_EAGAIN) return 0;
	if (ch < 0) return ch;
	*out = ch;
	if (!reads_left && ch == KEY_ESC) ++reads_left;
	return 1;
#else
	return console_read((char *)out, 1u);
#endif
}

/**
 * Replace replay queue with length bytes and reset index; caller supplies
 * readable bytes and length<=8. No append/overflow validation; replay is
 * decoded again, not literal delivery.
 */
static void key_replay(const uint8_t *bytes, uint8_t length)
{
	uint8_t i;

	decoder.replay_length = length;
	decoder.replay_at = 0u;
	for (i = 0u; i < length; ++i) {
		decoder.replay[i] = bytes[i];
	}
}

/**
 *  Reset only local parser, sequence/replay lengths and ready key; retained
 * array bytes are outside lengths.
 * @see user/sdk/include/kos/key.h for caller contract.
 */
#ifdef KOS_UI_DIRECT
void ui_keys_begin(int handle)
{
	ui_keyboard = handle;
#else
void key_reset(void)
{
#endif
	decoder.state = KEY_STATE_NORMAL;
	decoder.length = 0u;
	decoder.replay_length = 0u;
	decoder.replay_at = 0u;
	decoder.ready = KEY_NONE;
	decoder.ready_valid = 0u;
}

/**
 * Publish KEY_ESC, reset parser and copy accumulated sequence into replay
 * queue before clearing its length. Replayed NUL is ignored and embedded ESC
 * is parsed again; no lossless literal replay guarantee.
 */
static void key_reject(void)
{
	decoder.state = KEY_STATE_NORMAL;
	decoder.ready = KEY_ESC;
	decoder.ready_valid = 1u;
	key_replay(decoder.sequence, decoder.length);
	decoder.length = 0u;
}

/**
 * Publish one ready key and reset parser/sequence length; replay queue
 * remains. Caller owns the shared decoder transition.
 */
static void key_deliver(key_code_t key)
{
	decoder.state = KEY_STATE_NORMAL;
	decoder.length = 0u;
	decoder.ready = key;
	decoder.ready_valid = 1u;
}

/**
 * Translate CSI A/B/C/D/H/F to navigation keys; all other final bytes return
 * KEY_NONE. Pure lookup, no state mutation.
 *
 * Implementation walkthrough:
 * 1. Select supported final navigation letter without changing decoder state.
 * 2. Reject every other final letter with KEY_NONE; outer state machine owns
 * replay.
 */
static key_code_t key_csi_letter(uint8_t ch)
{
	/* Phase 1 — Select supported final navigation letter without changing
	 * decoder state. */
	switch (ch) {
	case 'A':
		return KEY_UP;
	case 'B':
		return KEY_DOWN;
	case 'C':
		return KEY_RIGHT;
	case 'D':
		return KEY_LEFT;
	case 'H':
		return KEY_HOME;
	case 'F':
		return KEY_END;
	/* Phase 2 — Reject every other final letter with KEY_NONE; outer
	 * state machine owns replay. */
	default:
		return KEY_NONE;
	}
}

/**
 * Translate supported numeric CSI tilde values to Insert/Delete/Page/F5..F12;
 * unlisted values return KEY_NONE. Pure lookup, no parser ownership.
 *
 * Implementation walkthrough:
 * 1. Select supported Insert/Delete/Page/function tilde parameter.
 * 2. Reject unknown numeric value without consuming or modifying parser
 * storage.
 */
static key_code_t key_csi_number(uint16_t value)
{
	/* Phase 1 — Select supported Insert/Delete/Page/function tilde
	 * parameter. */
	switch (value) {
	case 2u:
		return KEY_INSERT;
	case 3u:
		return KEY_DELETE;
	case 5u:
		return KEY_PGUP;
	case 6u:
		return KEY_PGDN;
	case 15u:
		return KEY_F5;
	case 17u:
		return KEY_F6;
	case 18u:
		return KEY_F7;
	case 19u:
		return KEY_F8;
	case 20u:
		return KEY_F9;
	case 21u:
		return KEY_F10;
	case 23u:
		return KEY_F11;
	case 24u:
		return KEY_F12;
	/* Phase 2 — Reject unknown numeric value without consuming or
	 * modifying parser storage. */
	default:
		return KEY_NONE;
	}
}

/**
 * Translate SS3 H/F to Home/End and P/Q/R/S to F1..F4; return KEY_NONE otherwise. No parser state
 * changes.
 */
static key_code_t key_ss3_letter(uint8_t ch)
{
	switch (ch) {
	case 'H':
		return KEY_HOME;
	case 'F':
		return KEY_END;
	case 'P':
		return KEY_F1;
	case 'Q':
		return KEY_F2;
	case 'R':
		return KEY_F3;
	case 'S':
		return KEY_F4;
	default:
		return KEY_NONE;
	}
}

/**
 * Accumulate digits between leading[ and final~ in shared sequence, rejecting
 * nondigits. Unsigned16 accumulation wraps without overflow checking, so
 * overlong values can alias a supported key. Delegate numeric mapping; caller
 * maintains sequence bounds.
 */
static key_code_t key_csi_number_complete(void)
{
	uint16_t value = 0u;
	uint8_t i;

	for (i = 1u; (uint8_t)(i + 1u) < decoder.length; ++i) {
		if (decoder.sequence[i] < (uint8_t)'0' ||
		    decoder.sequence[i] > (uint8_t)'9') {
			return KEY_NONE;
		}
		value = (uint16_t)((value << 3) + (value << 1) +
				   (uint16_t)(decoder.sequence[i] -
					      (uint8_t)'0'));
	}
	return key_csi_number(value);
}

/**
 * Consume replay and route bytes until ready key, no input or negative error. NORMAL
 * ignores NUL; ESC uses immediate lookahead; CSI/SS3 retain partial state
 * across no-input/error. Negative ESC lookahead can lose the consumed ESC.
 * Unknown sequences publish ESC then replay through decoder. Singleton parser
 * and ready slot require serialized use.
 *
 * Implementation walkthrough:
 * 1. First preserve an already staged key, else consume replay before device
 * input.
 * 2. Handle ordinary byte/NUL or immediate ESC lookahead; lookahead error can
 * drop ESC.
 * 3. Append bounded CSI bytes, map short letters or accumulate tilde digits;
 * partial state survives empty/error.
 * 4. Resolve SS3 function letter or publish ESC and replay unknown bytes
 * through normal decoding.
 */
static int key_decode(void)
{
	uint8_t ch;
	uint8_t next;
	key_code_t key;
	int result;

	/* Phase 1 — First preserve an already staged key, else consume replay
	 * before console input. */
	for (;;) {
		if (decoder.ready_valid != 0u) {
			return 1;
		}
		result = key_read(&ch);
		if (result <= 0) {
			return result;
		}
		switch (decoder.state) {
		/* Phase 2 — Handle ordinary byte/NUL or immediate ESC
		 * lookahead; lookahead error can drop ESC. */
		case KEY_STATE_NORMAL:
			if (ch == 0u) {
				continue;
			}
			if (ch == 0x1Bu) {
				/* Immediate look-ahead: a lone ESC is a complete
				 * key and never leaves the parser waiting. */
				result = key_read(&next);
				if (result < 0) {
					return result;
				}
				if (result == 0) {
					key_deliver(KEY_ESC);
					return 1;
				}
				if (next == (uint8_t)'[') {
					decoder.sequence[0] = next;
					decoder.length = 1u;
					decoder.state = KEY_STATE_CSI;
					continue;
				}
				if (next == (uint8_t)'O') {
					decoder.sequence[0] = next;
					decoder.length = 1u;
					decoder.state = KEY_STATE_SS3;
					continue;
				}
				/* ESC, then the byte as itself. */
				key_deliver(KEY_ESC);
				key_replay(&next, 1u);
				return 1;
			}
			decoder.ready = (key_code_t)ch;
			decoder.ready_valid = 1u;
			return 1;

		/* Phase 3 — Append bounded CSI bytes, map short letters or
		 * accumulate tilde digits; partial state survives
		 * empty/error. */
		case KEY_STATE_CSI:
			if (decoder.length >= KEY_SEQUENCE_MAX) {
				key_reject();
				return 1;
			}
			decoder.sequence[decoder.length] = ch;
			++decoder.length;
			if (ch == 0u) {
				key_reject();
				return 1;
			}
			if (decoder.length == 2u) {
				key = key_csi_letter(ch);
				if (key != KEY_NONE) {
					key_deliver(key);
					return 1;
				}
			}
			if (ch == (uint8_t)'~') {
				key = key_csi_number_complete();
				if (key == KEY_NONE) {
					key_reject();
				} else {
					key_deliver(key);
				}
				return 1;
			}
			if (ch >= (uint8_t)'0' && ch <= (uint8_t)'9') {
				if (decoder.length >= KEY_SEQUENCE_MAX) {
					key_reject();
					return 1;
				}
				continue;
			}
			key_reject();
			return 1;

		/* Phase 4 — Resolve SS3 function letter or publish ESC and
		 * replay unknown bytes through normal decoding. */
		default: /* KEY_STATE_SS3 */
			if (decoder.length >= KEY_SEQUENCE_MAX) {
				key_reject();
				return 1;
			}
			decoder.sequence[decoder.length] = ch;
			++decoder.length;
			if (decoder.length == 2u) {
				key = key_ss3_letter(ch);
				if (key != KEY_NONE) {
					key_deliver(key);
					return 1;
				}
			}
			key_reject();
			return 1;
		}
	}
}

#ifdef KOS_UI_DIRECT
/** Keep the borrowed channel local to the private decoder. */
int ui_key_wait(uint8_t pointer)
{
	return kos_input_wait((uint8_t)ui_keyboard, pointer);
}

int ui_key_poll(void)
{
	int result;
	reads_left = KEY_SEQUENCE_MAX + 1;
	result = key_decode();
	if (result <= 0) return result;
	result = decoder.ready;
	decoder.ready = KEY_NONE;
	decoder.ready_valid = 0;
	return result;
}
#else
/**
 *  Drive shared decoder and return1 if key staged,0 if no complete key, or
 * negative console error.
 * @see user/sdk/include/kos/key.h for caller contract.
 */
int key_pending(void)
{
	int result = key_decode();

	return result > 0 ? 1 : result;
}

/**
 *  Drive shared decoder, return and consume ready key; map no-input and ALL
 * input errors to KEY_NONE.
 * @see user/sdk/include/kos/key.h for caller contract.
 */
key_code_t key_poll(void)
{
	key_code_t key;

	if (key_decode() <= 0) {
		return KEY_NONE;
	}
	key = decoder.ready;
	decoder.ready = KEY_NONE;
	decoder.ready_valid = 0u;
	return key;
}
#endif
