/** Keyboard decoding belongs to the foreground console session. The TUI
 * gates access and polls an optional mouse only after an empty key poll. */
#include "tui_internal.h"
#include "kos/key.h"
#include "kos.h"

/** Only a live TUI may stage keys. Never clear the shared decoder on
 * first use, since it can already own a key or an incomplete sequence. */
int tui_key_pending(void)
{
	if (tui_state.initialized == 0u) {
		return -KOS_EINVAL;
	}
	return key_pending();
}

/**
 * @brief Return SDK key first, else poll enabled mouse once.
 * Uninitialized/no key/read error returns NONE; mouse event returns MOUSE. Shared
 * decoder/hook state is nonreentrant.
 */
tui_key_t tui_pollkey(void)
{
	tui_key_t key;

	if (tui_state.initialized == 0u) {
		return TUI_KEY_NONE;
	}
	key = key_poll();
	if (key == TUI_KEY_NONE &&
	    tui_mouse_hook != (const struct tui_mouse_hook *)0 &&
	    tui_mouse_hook->poll() > 0) {
		return TUI_KEY_MOUSE;
	}
	return key;
}

/** The locked wait never consumes a device sample. Poll again on any
 * wake, including timer delivery and the periodic mouse retry. */
tui_key_t tui_getkey(void)
{
	tui_key_t key;
	if (!tui_state.initialized) return TUI_KEY_NONE;
	while ((key = tui_pollkey()) == TUI_KEY_NONE) {
		if (kos_input_wait(0, tui_mouse_hook != 0) < 0) return TUI_KEY_NONE;
	}
	return key;
}
