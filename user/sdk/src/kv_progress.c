/** A gauge that the program moves while it works. */
#include "kv_dialog.h"

#define GAUGE 4u
#define TEXT 5u
#define LINE 40u

static uint16_t window; /* zero without one */
static uint8_t cancelled;

int kv_progress_open(const char *title, uint16_t most)
{
	struct kv_widget *w;
	int rc;

	kv_d_begin();
	(void)kv_d_add(KV_LABEL, TEXT, KV_D_EDGE, 8, KV_RIGHT(KV_D_EDGE), 8, "", LINE);
	w = kv_d_add(KV_PANEL, GAUGE, KV_D_EDGE, 20, KV_RIGHT(KV_D_EDGE), 10, 0, 0);
	w->flags |= KV_BORDER;
	w->state = KV_GAUGE;
	w->count = most;
	(void)kv_d_button(KV_CANCEL, 0, "Cancel");
	rc = kv_d_open(title, 264, 57, 0, &window);
	if (rc) window = 0;
	cancelled = 0;
	return rc;
}

int kv_progress(uint16_t value, const char *text)
{
	struct kv_packet e;
	struct kv_widget w;
	int rc;

	if (!window) return 0;
	w.pos = value;
	rc = kv_update(window, GAUGE, KV_POS, &w);
	if (!rc && text) rc = kv_text(window, TEXT, text);
	if (rc < 0) return rc;
	while ((rc = kv_event(&e)) > 0)
		if (kv_d_event(window, &e)) cancelled = 1;
	return rc < 0 ? rc : cancelled ? KV_CANCEL : 0;
}

void kv_progress_close(void)
{
	if (window) (void)kv_close(window);
	window = 0;
}
