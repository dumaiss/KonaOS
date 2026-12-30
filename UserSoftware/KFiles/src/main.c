/** The loop of the file browser.
 *
 * KView starts it with the desktop and sends KV_OPEN when the user wants to
 * see a folder. Between two windows it only sleeps. */
#include "files.h"
#include "kos/kres_konaos.h"

uint8_t open_due;

/** Events that may also arrive while a dialog is open. */
static void others(const struct kv_packet *p)
{
	struct window *w;

	if (p->op == KV_OPEN) {
		open_due = p->data.b[2] ? 2 + p->data.b[3] : 1;
		return;
	}
	w = window_find(p->data.w[0]);
	if (!w) return;
	if (p->op == KV_NEED_ROWS) (void)folder_rows(w, p->data.w[2], p->data.b[3]);
	else if (p->op == KV_FOCUS && p->data.b[2]) front = w;
	else if (p->op == KV_WIDGET && p->data.b[2] == LIST && p->data.b[3] != KV_RIGHT_CLICK)
		w->row = p->data.w[2];
}

void handle(const struct kv_packet *p)
{
	struct window *w;
	uint8_t i;

	others(p);
	if (p->op == KV_OPEN) return;
	w = window_find(p->data.w[0]);
	if (!w) return;
	switch (p->op) {
	case KV_CLOSE_REQUEST: window_close(w); break;
	case KV_MENU: command(w, p->data.b[2]); break;
	case KV_WIDGET:
		if (p->data.b[3] == KV_OPENED) command(w, OPEN);
		break;
	case KV_KEY:
		for (i = 0; i < p->data.b[3]; ++i) {
			/* Backspace is one of two, depending on the keyboard. */
			if (p->data.w[2 + i] == '\b' || p->data.w[2 + i] == 127) command(w, UP);
			else if (p->data.w[2 + i] == KEY_DELETE) command(w, DELETE);
		}
		break;
	}
}

int main(void)
{
	static char path[KOS_PATH_MAX];
	struct kv_packet p;
	struct window *w;
	uint8_t busy, due;
	int rc = kv_connect(ZONE_PAGE);

	if (rc) return rc == -KOS_EHELD ? KV_RESTART : 1;
	kv_others = others;
	kres_install(&kres_io_konaos_read, 0);
	for (;;) {
		while ((rc = kv_event(&p)) > 0) handle(&p);
		if (rc < 0) break;
		if (open_due) {
			due = open_due;
			open_due = 0;
			if (kv_get_text(0, 0, path, sizeof path)) continue;
			if (due == 1) window_folder(path);
			else start_for(path, due == 2);
			continue;
		}
		/* Sizes arrive while nothing else is to do, the front first. */
		busy = front ? folder_sizes(front) : 0;
		for (w = window; !busy && w < window + WINDOWS; ++w)
			if (w->id) busy = folder_sizes(w);
		rc = kv_wait(0, busy ? KOS_POLL : KOS_FOREVER);
		if (rc < 0) break;
	}
	return rc == -KOS_ESTALE ? 0 : 2;
}
