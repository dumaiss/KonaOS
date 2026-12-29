/** One row of a list. */
#include "kv_dialog.h"

#define LIST 4u
#define COLUMNS 40u

static const char *const *names;

/** A few rows at a time, so that the buffer on the stack stays small. */
static void rows(const struct kv_packet *e)
{
	uint8_t text[COLUMNS + 1];
	uint16_t first = e->data.w[2];
	uint8_t n, left = e->data.b[3];

	for (; left; --left, ++first) {
		n = strlen(names[first]);
		if (n > COLUMNS) n = COLUMNS;
		text[0] = n;
		memcpy(text + 1, names[first], n);
		if (kv_rows(e->data.w[0], LIST, first, 1, text, n + 1u)) return;
	}
}

int kv_choice(const char *title, const char *const *list, uint8_t count, uint8_t selected)
{
	struct kv_packet e;
	struct kv_widget *w;
	uint16_t window, row = selected;
	int rc;

	kv_d_begin();
	w = kv_d_add(KV_LIST, LIST, KV_D_EDGE, 8, KV_RIGHT(KV_D_EDGE), 72, 0, 0);
	w->flags |= KV_FOCUSED | KV_BORDER;
	w->count = count;
	w->state = row;
	if (selected > 3) w->pos = selected - 3;
	w = kv_d_button(KV_ACCEPT, 0, "OK");
	w->flags |= KV_DEFAULT;
	(void)kv_d_button(KV_CANCEL, 1, "Cancel");
	names = list;
	kv_d_rows = rows;
	rc = kv_d_open(title, 216, 109, KV_MODAL, &window);
	if (rc) return rc;
	for (;;) {
		while ((rc = kv_event(&e)) > 0) {
			if (e.op == KV_WIDGET && e.data.w[0] == window && e.data.b[2] == LIST &&
			    e.data.b[3] != KV_RIGHT_CLICK) row = e.data.w[2];
			rc = kv_d_event(window, &e);
			if (!rc || (rc == KV_ACCEPT && row >= count)) continue;
			(void)kv_close(window);
			return rc == KV_ACCEPT ? (int)row : KV_NO_CHOICE;
		}
		if (rc < 0) return rc;
		rc = kv_wait(0, KOS_FOREVER);
		if (rc < 0) return rc;
	}
}
