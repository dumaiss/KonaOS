/** A short text and one to three buttons. */
#include "kv_dialog.h"

#define LINE 40u
#define LINES 4u

int kv_alert(const char *title, const char *text, const char *accept,
	     const char *decline, const char *cancel)
{
	static char line[LINE + 1]; /* small stacks */
	struct kv_widget *w;
	uint16_t window;
	uint8_t n, lines = 0;
	int rc;

	kv_d_begin();
	while (*text && lines < LINES) {
		for (n = 0; *text && *text != '\n'; ++text)
			if (n < LINE) line[n++] = *text;
		if (*text) ++text;
		line[n] = 0;
		(void)kv_d_add(KV_LABEL, 0, KV_D_EDGE, 8 + 9 * lines, KV_RIGHT(KV_D_EDGE), 8, line, 0);
		++lines;
	}
	w = kv_d_button(KV_ACCEPT, 0, accept);
	if (w && !kv_d_careful) w->flags |= KV_DEFAULT | KV_FOCUSED;
	if (decline) (void)kv_d_button(KV_DECLINE, 1, decline);
	if (cancel) {
		w = kv_d_button(KV_CANCEL, decline ? 2 : 1, cancel);
		if (w && decline) w->x = KV_D_EDGE; /* on its own at the left */
		if (w && kv_d_careful) w->flags |= KV_DEFAULT | KV_FOCUSED;
	}
	kv_d_careful = 0;
	rc = kv_d_open(title, 264, 37 + 9 * lines, KV_MODAL, &window);
	if (rc) return rc;
	rc = kv_d_wait(window);
	if (rc < 0) return rc;
	(void)kv_close(window);
	/* Closing the window is an answer that must exist. */
	if (rc == KV_CANCEL && !cancel) rc = decline ? KV_DECLINE : KV_ACCEPT;
	return rc;
}
