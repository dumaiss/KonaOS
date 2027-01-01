/** The common part of all dialogs: an ordinary window of ordinary widgets. */
#include "kv_dialog.h"

void (*kv_others)(const struct kv_packet *event);
void (*kv_d_rows)(const struct kv_packet *event);
uint8_t kv_d_careful;

static uint8_t block[KV_D_BYTES];
static uint8_t records, number;
static uint16_t used; /* bytes of texts, which stand behind the last record */
#define TEXTS (block + KV_D_RECORDS * sizeof(struct kv_widget))
#define TEXT_ROOM (KV_D_BYTES - KV_D_RECORDS * sizeof(struct kv_widget))

void kv_d_begin(void)
{
	memset(block, 0, sizeof block);
	records = 0;
	used = 1;
	kv_d_rows = 0;
}

struct kv_widget *kv_d_add(uint8_t kind, uint8_t id, int x, int y, int w, int h,
			   const char *text, uint8_t room)
{
	struct kv_widget *r = (struct kv_widget *)block + records;
	uint8_t n;

	if (records == KV_D_RECORDS) return 0;
	r->id = id;
	r->kind = kind;
	r->parent = KV_ROOT;
	r->flags = KV_VISIBLE | KV_ENABLED;
	r->x = x;
	r->y = y;
	r->w = w;
	r->h = h;
	if (text) {
		n = strlen(text);
		if (room && n > room) n = room;
		r->text = used;
		if (room > n) used += room - n;
		if (used + n + 1u > TEXT_ROOM) return 0;
		memcpy(TEXTS + r->text, text, n);
		used += n + 1u;
		r->count = room;
	}
	++records;
	return r;
}

struct kv_widget *kv_d_button(uint8_t id, uint8_t place, const char *text)
{
	return kv_d_add(KV_BUTTON, id, -KV_D_EDGE - KV_D_BUTTON - 72 * place, -21, KV_D_BUTTON, 15,
			text, 0);
}

/** A refusal must not look like the number of a button. */
static int failed(int status)
{
	if (status <= 0) return status;
	return status == KV_NO_ROOM ? -KOS_ENOSPC : status == KV_BAD ? -KOS_EINVAL : -KOS_ENOTSUP;
}

int kv_d_open(const char *title, uint16_t width, uint16_t height, uint8_t flags,
	      uint16_t *window)
{
	uint16_t size = records * sizeof(struct kv_widget), id = KV_WINDOW_LIBRARY + number++;
	int rc;

	rc = kv_create_flags(id, KV_CENTRED, KV_CENTRED, width + KV_D_FRAME_W,
			     height + KV_D_FRAME_H, KV_DIALOG | flags);
	if (rc) return failed(rc);
	memmove(block + size, TEXTS, used);
	rc = kv_title(id, title);
	if (!rc) rc = kv_widgets(id, block, size + used, records);
	if (!rc) rc = kv_show(id);
	if (rc) (void)kv_close(id);
	*window = id;
	return failed(rc);
}

int kv_d_event(uint16_t window, const struct kv_packet *e)
{
	if (e->data.w[0] != window) {
		/* What an earlier dialog has left behind concerns nobody. */
		if (kv_others && e->data.w[0] < KV_WINDOW_LIBRARY) kv_others(e);
		return 0;
	}
	if (e->op == KV_CLOSE_REQUEST) return KV_CANCEL;
	if (e->op == KV_NEED_ROWS && kv_d_rows) kv_d_rows(e);
	if (e->op != KV_WIDGET) return 0;
	if (e->data.b[3] == KV_PRESSED) return e->data.b[2];
	return e->data.b[3] == KV_OPENED ? KV_ACCEPT : 0;
}

int kv_d_wait(uint16_t window)
{
	struct kv_packet e;
	int rc;

	for (;;) {
		while ((rc = kv_event(&e)) > 0) {
			rc = kv_d_event(window, &e);
			if (rc) return rc;
		}
		if (rc < 0) return rc;
		rc = kv_wait(0, KOS_FOREVER);
		if (rc < 0) return rc;
	}
}
