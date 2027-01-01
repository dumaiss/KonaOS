/** The widgets for settings and pictures, behind three tabs. A tab is only
 * a row of titles: the program shows one panel and hides the others. */
#include "gallery.h"

enum {
	TABS = 1, PAGES, /* and two more */
	ICONS = 5, SAVE, SOUND, LEFT, MIDDLE, RIGHT, SPEED, COUNTRY, VOLUME, ACROSS, DOWN,
	LETTERS, PAD, PICTURE, DEEP, BESIDE, SAID
};
#define ROOM 40u
#define PICTURE_ROWS 400u
#define PICTURE_SEEN 90u

/** Panels come first, so their places are 1 to 3. */
static const struct item items[] = {
	{{TABS, KV_TABS, KV_ROOT, SHOWN | KV_FOCUSED, 0, 2, KV_RIGHT(0), 13, 0, 0, 3, 0},
	 "Settings\0Matrix\0Pictures"},
	{{PAGES, KV_PANEL, KV_ROOT, SHOWN, 0, 16, KV_RIGHT(0), KV_BOTTOM(14), 0, 0, 0, 0}, 0},
	{{PAGES + 1, KV_PANEL, KV_ROOT, KV_ENABLED, 0, 16, KV_RIGHT(0), KV_BOTTOM(14), 0, 0, 0, 0}, 0},
	{{PAGES + 2, KV_PANEL, KV_ROOT, KV_ENABLED, 0, 16, KV_RIGHT(0), KV_BOTTOM(14), 0, 0, 0, 0}, 0},
	/* Settings */
	{{ICONS, KV_TOGGLE, 1, SHOWN, 12, 6, 140, 9, KV_ON, 0, 0, 0}, "Show the icons"},
	{{SAVE, KV_TOGGLE, 1, SHOWN, 12, 18, 140, 9, 0, 0, 0, 0}, "Save on exit"},
	{{SOUND, KV_TOGGLE, 1, KV_VISIBLE, 12, 30, 140, 9, KV_ON, 0, 0, 0}, "Disabled"},
	{{LEFT, KV_TOGGLE, 1, SHOWN, 12, 50, 100, 9, 1, 0, 0, 0}, "Left"},
	{{MIDDLE, KV_TOGGLE, 1, SHOWN, 12, 62, 100, 9, 1 | KV_ON, 0, 0, 0}, "Middle"},
	{{RIGHT, KV_TOGGLE, 1, SHOWN, 12, 74, 100, 9, 1, 0, 0, 0}, "Right"},
	{{0, KV_LABEL, 1, SHOWN, 180, 8, 60, 8, 0, 0, 0, 0}, "Speed"},
	{{SPEED, KV_CYCLE, 1, SHOWN, 240, 6, 120, 12, 0, 0, 3, 1}, "Slow\0Normal\0Fast"},
	{{0, KV_LABEL, 1, SHOWN, 180, 26, 60, 8, 0, 0, 0, 0}, "Coffee"},
	{{COUNTRY, KV_CYCLE, 1, SHOWN, 240, 24, 120, 12, 0, 0, 7, 0},
	 "Kona\0Colombia\0Ethiopia\0Java\0Kenya\0Santos\0Sumatra"},
	{{0, KV_LABEL, 1, SHOWN, 180, 46, 60, 8, 0, 0, 0, 0}, "Volume"},
	{{VOLUME, KV_SCROLLBAR, 1, SHOWN, 240, 45, 160, 9, KV_SLIDER, 0, 15, 8}, 0},
	{{ACROSS, KV_SCROLLBAR, 1, SHOWN, 180, 70, 220, 10, 0, 20, 100, 30}, 0},
	{{DOWN, KV_SCROLLBAR, 1, SHOWN, 420, 6, 10, 74, 0, 10, 100, 50}, 0},
	/* Matrix */
	{{LETTERS, KV_MATRIX, 2, SHOWN, 12, 6, 242, 65, 0, 0, KV_CELLS(8, 4), 11},
	 "@\0A\0B\0C\0D\0E\0F\0G\0H\0I\0J\0K\0L\0M\0N\0O\0"
	 "P\0Q\0R\0S\0T\0U\0V\0W\0X\0Y\0Z\0[\0\\\0]\0^\0_"},
	{{PAD, KV_MATRIX, 2, SHOWN | KV_BORDER, 300, 6, 122, 65, 0, 0, KV_CELLS(4, 4), KV_NO_ROW},
	 "7\0" "8\0" "9\0/\0" "4\0" "5\0" "6\0*\0" "1\0" "2\0" "3\0-\0" "0\0.\0=\0+"},
	/* Pictures. The bar belongs to the first one. */
	{{PICTURE, KV_IMAGE, 3, SHOWN | KV_BORDER, 12, 4, 164, PICTURE_SEEN + 2, 0, 0, PICTURE_ROWS, 0}, 0},
	{{BESIDE, KV_SCROLLBAR, 3, SHOWN, 174, 4, 10, PICTURE_SEEN + 2, 0, PICTURE_SEEN,
	  PICTURE_ROWS, 0}, 0},
	{{DEEP, KV_IMAGE, 3, SHOWN, 210, 4, 90, 60, KV_DEEP, 0, 60, 0}, 0},
	{{SAID, KV_LABEL, KV_ROOT, SHOWN, 8, KV_BOTTOM(11), KV_RIGHT(8), 8, 0, 0, ROOM, 0},
	 "Tab, arrows and Space, or the mouse"},
};

static void say(const char *what, uint16_t value)
{
	static char line[ROOM + 1];
	uint8_t n = strlcpy(line, what, 30);

	*number(line + n, value, 5) = 0;
	(void)kv_text(CONTROLS, SAID, line);
}

/** Two pictures without a file: waves in four greys, and all colours. */
static uint8_t *picture_row(uint8_t *to, uint16_t row)
{
	static const uint8_t wave[] = { 0, 4, 8, 11, 13, 14, 13, 11, 8, 4, 0, 252, 248, 245, 243,
					242, 243, 245, 248, 252 };
	static const uint8_t shade[] = { 0xff, 0xfe, 0xea, 0xa9, 0x55, 0x54, 0x40, 0x00 };
	uint8_t i, at;

	*to++ = 40;
	for (i = 0; i < 40; ++i) {
		at = (uint8_t)row + wave[(i + (uint8_t)(row >> 3)) % sizeof wave];
		*to++ = shade[at >> 2 & 7u];
	}
	return to;
}

static uint8_t *deep_row(uint8_t *to, uint16_t row)
{
	uint8_t i, colour = (uint8_t)row / 20u * 5u;

	*to++ = 45;
	for (i = 0; i < 45; ++i) *to++ = (colour + i / 9u) * 17u;
	return to;
}

static void rows(uint8_t id, uint16_t first, uint8_t count)
{
	uint8_t *p;
	uint8_t n, i;

	for (; count; count -= n, first += n) {
		n = count < 16u ? count : 16u;
		for (p = block, i = 0; i < n; ++i)
			p = id == PICTURE ? picture_row(p, first + i) : deep_row(p, first + i);
		if (kv_rows(CONTROLS, id, first, n, block, p - block)) return;
	}
}

static void page(uint8_t which)
{
	struct kv_widget w;
	uint8_t i, pass;

	/* Hide the old one first. */
	for (pass = 0; pass < 2; ++pass)
		for (i = 0; i < 3; ++i) {
			if ((i == which) != pass) continue;
			w.flags = i == which ? SHOWN : KV_ENABLED;
			(void)kv_update(CONTROLS, PAGES + i, KV_FLAGS, &w);
		}
}

static void changed(uint8_t id, uint16_t value)
{
	static const char *const what[] = {
		"Icons", "Save", "", "Left", "Middle", "Right", "Speed", "Coffee", "Volume",
		"Across", "Down", "Letter", "Key"
	};
	struct kv_widget w;

	if (id == TABS) page(value);
	else if (id == BESIDE) {
		w.pos = value;
		(void)kv_update(CONTROLS, PICTURE, KV_POS, &w);
	}
	else say(what[id - ICONS], value == KV_ON ? 1 : value);
}

void controls_event(const struct kv_packet *e)
{
	switch (e->op) {
	case KV_CLOSE_REQUEST: (void)kv_close(CONTROLS); break;
	case KV_NEED_ROWS: rows(e->data.b[2], e->data.w[2], e->data.b[3]); break;
	case KV_WIDGET:
		if (e->data.b[3] == KV_CHANGED) changed(e->data.b[2], e->data.w[2]);
		else if (e->data.b[3] == KV_PRESSED) say("Pressed", e->data.w[2]);
		break;
	}
}

void controls_open(void)
{
	if (!kv_show(CONTROLS)) return;
	if (!kv_create(CONTROLS, 30, 40, 450, 146) && !kv_title(CONTROLS, "More widgets") &&
	    !build(CONTROLS, items, sizeof items / sizeof *items)) (void)kv_show(CONTROLS);
	else (void)kv_close(CONTROLS);
}
