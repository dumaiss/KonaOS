/** One field. */
#include "kv_dialog.h"

#define FIELD 4u

int kv_prompt(const char *title, const char *label, char *text, uint8_t most)
{
	struct kv_widget *w;
	uint16_t window;
	int rc, got;

	if (!most || most > 200u) return -KOS_EINVAL;
	kv_d_begin();
	(void)kv_d_add(KV_LABEL, 0, KV_D_EDGE, 8, KV_RIGHT(KV_D_EDGE), 8, label, 0);
	w = kv_d_add(KV_INPUT, FIELD, KV_D_EDGE, 20, KV_RIGHT(KV_D_EDGE), 12, text, most);
	if (!w) return -KOS_EINVAL;
	w->flags |= KV_FOCUSED;
	w->state = KV_SELECTED;
	w->pos = 255;
	w = kv_d_button(KV_ACCEPT, 0, "OK");
	if (w) w->flags |= KV_DEFAULT;
	if (!kv_d_button(KV_CANCEL, 1, "Cancel")) return -KOS_EINVAL;
	rc = kv_d_open(title, 264, 61, KV_MODAL, &window);
	if (rc) return rc;
	rc = kv_d_wait(window);
	if (rc < 0) return rc;
	if (rc == KV_ACCEPT) {
		got = kv_get_text(window, FIELD, text, most + 1u);
		if (got) rc = got < 0 ? got : -KOS_EIO;
	}
	if (rc > 0) (void)kv_close(window);
	return rc;
}
