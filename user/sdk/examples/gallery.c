/** Widget Gallery: every widget that the KView desktop knows so far.
 *
 * The desktop draws and scrolls everything by itself. This program hands
 * over rows when asked, and says in the last line what the user did. Press
 * "Busy 5 s" and go on using the window: the lists and buttons still react,
 * only new rows and the last line have to wait.
 *
 * The window opens maximized. Ctrl+R gives it a frame, and the Window menu
 * can move and size it. */
#include "kos.h"
#include "kos/desktop.h"
#include "zones.h"
#include "kos/process.h"

#define WINDOW 1u
enum { STEP = 1, HIDE, BUSY, OFF, FIRST, LAST, GAUGE, SAID, LABELS, MANY, FEW };

#define SHOWN (KV_VISIBLE | KV_ENABLED)
#define MANY_ROWS 1000u
#define FEW_ROWS 60u
#define SAID_ROOM 60u

/** A record and its text. The program turns these into one block. */
struct item {
	struct kv_widget w;
	const char *text;
};
/** Panels are parents by their place in this table. */
#define LEFT 0u
#define SMALL 1u
#define TEXTS 2u

static const struct item items[] = {
	{{0, KV_PANEL, KV_ROOT, SHOWN | KV_BORDER, 8, 3, 200, KV_BOTTOM(50), 0, 0, 0, 0}, "1000 rows"},
	{{0, KV_PANEL, KV_ROOT, SHOWN | KV_BORDER, 216, 3, KV_RIGHT(8), KV_BOTTOM(100),
	  0, 0, 0, 0}, "Small letters"},
	{{LABELS, KV_PANEL, KV_ROOT, SHOWN | KV_BORDER, 216, KV_BOTTOM(98), KV_RIGHT(8), 48,
	  0, 0, 0, 0}, "Labels"},
	{{MANY, KV_LIST, LEFT, SHOWN | KV_BORDER | KV_FOCUSED, 10, 14, KV_RIGHT(10),
	  KV_BOTTOM(7), 0, 0, MANY_ROWS, 0}, 0},
	{{FEW, KV_LIST, SMALL, SHOWN | KV_BORDER | KV_SMALL, 10, 14, KV_RIGHT(10),
	  KV_BOTTOM(6), KV_NO_ROW, 0, FEW_ROWS, 0}, 0},
	{{0, KV_LABEL, TEXTS, SHOWN, 10, 13, 60, 8, 0, 0, 0, 0}, "Left"},
	{{0, KV_LABEL, TEXTS, SHOWN, 76, 13, 60, 8, KV_CENTRE, 0, 0, 0}, "Centre"},
	{{0, KV_LABEL, TEXTS, SHOWN, 142, 13, 60, 8, KV_ALIGN_RIGHT, 0, 0, 0}, "Right"},
	{{0, KV_LABEL, TEXTS, SHOWN | KV_ACCENT, 10, 23, 30, 8, 0, 0, 0, 0}, "Red"},
	{{0, KV_LABEL, TEXTS, SHOWN, 40, 23, 30, 8, KV_COLOURS(5, 3), 0, 0, 0}, "Blue"},
	{{0, KV_LABEL, TEXTS, SHOWN, 76, 23, 60, 8, KV_COLOURS(3, 0) | KV_CENTRE, 0, 0, 0},
	 "Inverse"},
	{{0, KV_LABEL, TEXTS, KV_VISIBLE, 142, 23, 60, 8, KV_ALIGN_RIGHT, 0, 0, 0}, "Disabled"},
	{{0, KV_LABEL, TEXTS, SHOWN | KV_BORDER | KV_SMALL, 10, 33, KV_RIGHT(10), 12, KV_CENTRE,
	  0, 0, 0}, "A frame with small letters"},
	{{STEP, KV_BUTTON, KV_ROOT, SHOWN | KV_DEFAULT, 8, KV_BOTTOM(45), 64, 15, 0, 0, 0, 0}, "Step"},
	{{HIDE, KV_BUTTON, KV_ROOT, SHOWN, 80, KV_BOTTOM(45), 64, 15, 0, 0, 6, 0}, "Hide"},
	{{BUSY, KV_BUTTON, KV_ROOT, SHOWN, 152, KV_BOTTOM(45), 64, 15, 0, 0, 0, 0}, "Busy 5 s"},
	{{OFF, KV_BUTTON, KV_ROOT, KV_VISIBLE, 224, KV_BOTTOM(45), 64, 15, 0, 0, 0, 0}, "Disabled"},
	{{FIRST, KV_BUTTON, KV_ROOT, SHOWN | KV_SMALL, KV_RIGHT(130), KV_BOTTOM(44), 62, 12,
	  0, 0, 0, 0}, "First row"},
	{{LAST, KV_BUTTON, KV_ROOT, SHOWN | KV_SMALL, KV_RIGHT(70), KV_BOTTOM(44), 62, 12,
	  0, 0, 0, 0}, "Last row"},
	{{GAUGE, KV_PANEL, KV_ROOT, SHOWN | KV_BORDER, 8, KV_BOTTOM(25), KV_RIGHT(8), 9,
	  KV_GAUGE, 0, 10, 0}, 0},
	{{SAID, KV_LABEL, KV_ROOT, SHOWN, 8, KV_BOTTOM(12), KV_RIGHT(8), 9,
	  0, 0, SAID_ROOM, 0}, "Use the mouse, the arrows, Tab, Enter"},
};
#define ITEMS (sizeof items / sizeof *items)

static uint8_t block[KV_BLOCK_BYTES];

/** Records first, then the texts. A text that can change gets its room. */
static int build(void)
{
	struct kv_widget *w = (struct kv_widget *)block;
	char *texts = (char *)(w + ITEMS);
	uint16_t at = 1;
	uint8_t i, n;

	for (i = 0; i < ITEMS; ++i, ++w) {
		*w = items[i].w;
		if (!items[i].text) continue;
		w->text = at;
		n = strlen(items[i].text);
		memcpy(texts + at, items[i].text, n + 1u);
		at += (w->count > n ? w->count : n) + 1u;
	}
	return kv_widgets(WINDOW, block, ITEMS * sizeof *w + at, ITEMS);
}

/** Write a number with leading blanks. Return the place after it. */
static char *number(char *to, uint16_t value, uint8_t digits)
{
	char *end = to + digits;
	uint8_t i;

	for (i = digits; i--; value /= 10u) to[i] = value || i == digits - 1 ? '0' + value % 10u : ' ';
	return end;
}

static void say(const char *what, uint16_t value)
{
	static char line[SAID_ROOM + 1];
	uint8_t n = strlcpy(line, what, 40);

	*number(line + n, value, 5) = 0;
	(void)kv_text(WINDOW, SAID, line);
}

/** One row: a byte with its length, then the characters. */
static uint8_t *row(uint8_t *to, uint8_t list, uint16_t n)
{
	static const char *const words[] = {
		"tide", "palm tree", "lava", "coffee", "coral reef", "wave", "island", "trade wind"
	};
	char *p = (char *)to + 1;

	p = number(p, n + 1u, 4);
	*p++ = ' ';
	*p++ = ' ';
	p += strlcpy(p, words[(n * 5u ^ n >> 3) & 7u], 12);
	if (list == FEW) p += strlcpy(p, " in forty letters a line", 26);
	*to = (char *)p - (char *)to - 1;
	return (uint8_t *)p;
}

static void rows(uint8_t list, uint16_t first, uint8_t count)
{
	uint8_t *p = block;
	uint8_t i;

	for (i = 0; i < count; ++i) p = row(p, list, first + i);
	(void)kv_rows(WINDOW, list, first, count, block, p - block);
}

static void pressed(uint8_t id)
{
	static uint8_t gauge, hidden; /* zero at the start */
	struct kv_widget w;

	memset(&w, 0, sizeof w);
	switch (id) {
	case STEP:
		gauge = gauge == 10 ? 0 : gauge + 1;
		w.pos = gauge;
		(void)kv_update(WINDOW, GAUGE, KV_POS, &w);
		say("Step", gauge);
		break;
	case HIDE:
		hidden ^= 1;
		w.flags = hidden ? KV_ENABLED | KV_BORDER : SHOWN | KV_BORDER;
		(void)kv_update(WINDOW, LABELS, KV_FLAGS, &w);
		(void)kv_text(WINDOW, HIDE, hidden ? "Show" : "Hide");
		break;
	case BUSY:
		(void)kv_text(WINDOW, SAID, "This program does not listen for five seconds");
		(void)kos_wait_any(0, 0, 781u, 0); /* 5 s in ticks of 6.4 ms */
		(void)kv_text(WINDOW, SAID, "It listens again");
		break;
	case FIRST:
	case LAST:
		w.state = id == FIRST ? 0 : MANY_ROWS - 1u;
		(void)kv_update(WINDOW, MANY, KV_STATE, &w);
		break;
	}
}

int main(void)
{
	struct kv_packet e;
	uint8_t sized = 0;
	int rc = kv_connect(ZONE_PAGE);

	if (rc == -KOS_EHELD) return KV_RESTART;
	if (rc) return 1;
	if (kv_create(WINDOW, 36, 22, 440, 178) || kv_title(WINDOW, "Widget Gallery") ||
	    build() || kv_show(WINDOW)) return 2;
	while ((rc = kv_wait(0, KOS_FOREVER)) > 0) {
		while (kv_event(&e) > 0) {
			switch (e.op) {
			case KV_CLOSE_REQUEST:
				return 0;
			case KV_NEED_ROWS:
				rows(e.data.b[2], e.data.w[2], e.data.b[3]);
				break;
			case KV_SIZE:
				/* Nothing to arrange: the widgets follow the edges. */
				if (sized++) say(e.data.b[6] ? "Maximized, width" : "Restored, width",
						 e.data.w[1]);
				break;
			case KV_KEY:
				say("Key", e.data.w[2]);
				break;
			case KV_WIDGET:
				if (e.data.b[3] == KV_PRESSED) pressed(e.data.b[2]);
				else if (e.data.b[3] == KV_CHANGED) say("Selected row", e.data.w[2] + 1u);
				else if (e.data.b[3] == KV_OPENED) say("Opened row", e.data.w[2] + 1u);
				else say("Right button on row", e.data.w[3] + 1u);
				break;
			}
		}
	}
	return rc == -KOS_ESTALE ? 0 : 3;
}
