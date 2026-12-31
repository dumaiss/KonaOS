/** The examples of docs/kview-sdk.md. book.py compiles them, takes the
 * pictures of the chapter, and checks that its code is the one below. */
#include "kos.h"
#include "kos/desktop.h"
#include "zones.h"

/* The host writes the number of a page here, from 1. */
volatile uint8_t page;
static uint16_t window;
#define WINDOW window

#define ON (KV_VISIBLE | KV_ENABLED)

static uint8_t block[KV_BLOCK_BYTES];

/** Records, then texts: the block that KView wants. */
static int put(const struct kv_widget *widgets, uint8_t count,
	       const void *texts, uint16_t bytes)
{
	uint16_t records = count * sizeof *widgets;

	memcpy(block, widgets, records);
	memcpy(block + records, texts, bytes);
	return kv_widgets(WINDOW, block, records + bytes, count);
}
#define PUT(widgets, texts) \
	put(widgets, sizeof widgets / sizeof *widgets, &texts, sizeof texts)

/* --- panel --- */
enum { DONE = 1 };
static const struct kv_widget panels[] = {
	{0, KV_PANEL, KV_ROOT, ON | KV_BORDER, 8, 4, 130, 40, 0, 1, 0, 0},
	{0, KV_LABEL, 0, ON, 12, 16, 100, 8, 0, 9, 0, 0},
	{0, KV_PANEL, KV_ROOT, ON, 150, 8, 130, 36, KV_COLOURS(3, 5), 0, 0, 0},
	{DONE, KV_PANEL, KV_ROOT, ON | KV_BORDER, 8, 52, 272, 10, KV_GAUGE, 0, 10, 6},
};
static const char panel_texts[] = "\0" "Printer\0" "Ready";

static void progress(uint16_t part)
{
	struct kv_widget w;

	w.pos = part;
	(void)kv_update(WINDOW, DONE, KV_POS, &w);
}

/* --- label --- */
enum { STATUS = 1 };
static const struct kv_widget labels[] = {
	{0, KV_LABEL, KV_ROOT, ON, 8, 4, 80, 8, 0, 1, 0, 0},
	{0, KV_LABEL, KV_ROOT, ON, 96, 4, 80, 8, KV_CENTRE, 6, 0, 0},
	{0, KV_LABEL, KV_ROOT, ON, 184, 4, 80, 8, KV_ALIGN_RIGHT, 13, 0, 0},
	{0, KV_LABEL, KV_ROOT, ON | KV_ACCENT, 8, 18, 80, 8, 0, 19, 0, 0},
	{0, KV_LABEL, KV_ROOT, ON, 96, 18, 80, 8, KV_COLOURS(3, 0) | KV_CENTRE, 27, 0, 0},
	{0, KV_LABEL, KV_ROOT, KV_VISIBLE, 184, 18, 80, 8, KV_ALIGN_RIGHT, 35, 0, 0},
	{0, KV_LABEL, KV_ROOT, ON | KV_BORDER | KV_SMALL, 8, 32, 256, 12, KV_CENTRE, 44, 0, 0},
	{STATUS, KV_LABEL, KV_ROOT, ON, 8, 50, 256, 8, 0, 70, 40, 0},
};
static const struct {
	char fixed[70], status[41];
} label_texts = {
	"\0" "Left\0" "Centre\0" "Right\0" "Warning\0" "Inverse\0" "Disabled\0"
	"A frame and small letters",
	"This text can change"
};

/* --- button --- */
enum { SAVE = 1, REVERT, DELETE, FIRST };
static const struct kv_widget buttons[] = {
	{SAVE, KV_BUTTON, KV_ROOT, ON | KV_DEFAULT, 8, 6, 64, 15, 0, 1, 0, 0},
	{REVERT, KV_BUTTON, KV_ROOT, ON | KV_FOCUSED, 80, 6, 64, 15, 0, 6, 0, 0},
	{DELETE, KV_BUTTON, KV_ROOT, KV_VISIBLE, 152, 6, 64, 15, 0, 13, 0, 0},
	{FIRST, KV_BUTTON, KV_ROOT, ON | KV_SMALL, 224, 7, 56, 12, 0, 20, 0, 0},
};
static const char button_texts[] = "\0" "Save\0" "Revert\0" "Delete\0" "First row";

static void enable(uint8_t id, uint8_t yes)
{
	struct kv_widget w;

	w.flags = yes ? KV_VISIBLE | KV_ENABLED : KV_VISIBLE;
	(void)kv_update(WINDOW, id, KV_FLAGS, &w);
}

static void button_event(const struct kv_packet *e)
{
	if (e->op != KV_WIDGET || e->data.b[3] != KV_PRESSED) return;
	switch (e->data.b[2]) {
	case SAVE:
		enable(DELETE, 1);
		break;
	case DELETE:
		enable(DELETE, 0);
		break;
	}
}

/* --- tabs --- */
enum { TABS = 1, PAGE }; /* the pages are PAGE, PAGE + 1 */
static const struct kv_widget tabs[] = {
	{TABS, KV_TABS, KV_ROOT, ON | KV_FOCUSED, 0, 2, KV_RIGHT(0), 13, 0, 1, 2, 0},
	{PAGE, KV_PANEL, KV_ROOT, ON, 0, 16, KV_RIGHT(0), KV_BOTTOM(0), 0, 0, 0, 0},
	{PAGE + 1, KV_PANEL, KV_ROOT, KV_ENABLED, 0, 16, KV_RIGHT(0), KV_BOTTOM(0), 0, 0, 0, 0},
	{0, KV_LABEL, 1, ON, 12, 8, 200, 8, 0, 15, 0, 0},
	{0, KV_LABEL, 2, ON, 12, 8, 200, 8, 0, 37, 0, 0},
};
static const char tab_texts[] = "\0" "General\0" "Sound\0"
	"What is on the page 1\0" "What is on the page 2";

static void tab_event(const struct kv_packet *e)
{
	struct kv_widget w;
	uint8_t shown;

	if (e->op != KV_WIDGET || e->data.b[2] != TABS || e->data.b[3] != KV_CHANGED) return;
	shown = e->data.w[2];
	w.flags = KV_ENABLED;
	(void)kv_update(WINDOW, PAGE + (shown ^ 1), KV_FLAGS, &w); /* hide first */
	w.flags = ON;
	(void)kv_update(WINDOW, PAGE + shown, KV_FLAGS, &w);
}

/* --- toggle --- */
enum { ICONS = 1, LEFT, MIDDLE, RIGHT };
static const struct kv_widget toggles[] = {
	{ICONS, KV_TOGGLE, KV_ROOT, ON | KV_FOCUSED, 12, 6, 120, 9, KV_ON, 1, 0, 0},
	{LEFT, KV_TOGGLE, KV_ROOT, ON, 160, 6, 80, 9, 1, 12, 0, 0},
	{MIDDLE, KV_TOGGLE, KV_ROOT, ON, 160, 18, 80, 9, 1 | KV_ON, 17, 0, 0},
	{RIGHT, KV_TOGGLE, KV_ROOT, ON, 160, 30, 80, 9, 1, 24, 0, 0},
};
static const char toggle_texts[] = "\0" "Show icons\0" "Left\0" "Middle\0" "Right";

static uint8_t icons, align; /* set at the start, like the records */

static void toggle_event(const struct kv_packet *e)
{
	uint8_t id = e->data.b[2];

	if (e->op != KV_WIDGET || e->data.b[3] != KV_CHANGED) return;
	if (id == ICONS) icons = e->data.w[2] == KV_ON;
	else align = id; /* only the one that is now on reports */
}

/* --- input --- */
enum { NAME = 1, OK };
#define LONGEST 30u
static const struct kv_widget inputs[] = {
	{0, KV_LABEL, KV_ROOT, ON, 8, 8, 36, 8, 0, 1, 0, 0},
	{NAME, KV_INPUT, KV_ROOT, ON | KV_FOCUSED, 48, 6, 150, 12, 0, 6, LONGEST, 4},
	{OK, KV_BUTTON, KV_ROOT, ON | KV_DEFAULT, 208, 5, 48, 15, 0, 37, 0, 0},
};
static const struct {
	char none, label[5], name[LONGEST + 1], ok[3];
} input_texts = {0, "Name", "Kona", "OK"};

static char name[LONGEST + 1];

static void input_event(const struct kv_packet *e)
{
	if (e->op == KV_WIDGET && e->data.b[2] == OK && e->data.b[3] == KV_PRESSED)
		(void)kv_get_text(WINDOW, NAME, name, sizeof name);
}

/* --- cycle --- */
enum { SPEED = 1, COFFEE };
static const struct kv_widget cycles[] = {
	{0, KV_LABEL, KV_ROOT, ON, 8, 8, 48, 8, 0, 1, 0, 0},
	{SPEED, KV_CYCLE, KV_ROOT, ON, 60, 6, 110, 12, 0, 7, 3, 1},
	{0, KV_LABEL, KV_ROOT, ON, 8, 24, 48, 8, 0, 24, 0, 0},
	{COFFEE, KV_CYCLE, KV_ROOT, ON | KV_FOCUSED, 60, 22, 110, 12, 0, 31, 5, 0},
};
static const char cycle_texts[] = "\0" "Speed\0" "Slow\0" "Normal\0" "Fast\0"
	"Coffee\0" "Kona\0" "Colombia\0" "Ethiopia\0" "Java\0" "Kenya";

static uint8_t speed, coffee;

static void cycle_event(const struct kv_packet *e)
{
	if (e->op != KV_WIDGET || e->data.b[3] != KV_CHANGED) return;
	if (e->data.b[2] == SPEED) speed = e->data.w[2];
	else coffee = e->data.w[2];
}

/* --- scrollbar --- */
enum { VOLUME = 1, ACROSS, DOWN };
static const struct kv_widget bars[] = {
	{VOLUME, KV_SCROLLBAR, KV_ROOT, ON | KV_FOCUSED, 8, 6, 180, 9, KV_SLIDER, 0, 15, 8},
	{ACROSS, KV_SCROLLBAR, KV_ROOT, ON, 8, 30, 180, 10, 0, 20, 100, 30},
	{DOWN, KV_SCROLLBAR, KV_ROOT, ON, 210, 6, 10, 60, 0, 10, 100, 50},
};
static const char no_texts[] = "";

static uint8_t volume;

static void bar_event(const struct kv_packet *e)
{
	if (e->op == KV_WIDGET && e->data.b[2] == VOLUME && e->data.b[3] == KV_CHANGED)
		volume = e->data.w[2]; /* 0 to 15 */
}

/* --- list --- */
enum { ISLANDS = 1 };
static const char *const islands[] = {
	"Hawai'i", "Maui", "O'ahu", "Kaua'i", "Moloka'i", "Lana'i", "Ni'ihau", "Kaho'olawe"
};
#define MANY (sizeof islands / sizeof *islands)
static const struct kv_widget lists[] = {
	{ISLANDS, KV_LIST, KV_ROOT, ON | KV_BORDER | KV_FOCUSED, 8, 4, 180, 62, 1, 0, MANY, 0},
};

static uint16_t chosen;

/** Each row: its length, then its characters. */
static void send_rows(uint16_t first, uint8_t count)
{
	uint8_t *p = block;
	uint8_t n, i;

	for (i = 0; i < count; ++i) {
		n = strlen(islands[first + i]);
		*p++ = n;
		memcpy(p, islands[first + i], n);
		p += n;
	}
	(void)kv_rows(WINDOW, ISLANDS, first, count, block, p - block);
}

static void list_event(const struct kv_packet *e)
{
	if (e->op == KV_NEED_ROWS) send_rows(e->data.w[2], e->data.b[3]);
	else if (e->op == KV_WIDGET && e->data.b[3] == KV_CHANGED) chosen = e->data.w[2];
	else if (e->op == KV_WIDGET && e->data.b[3] == KV_OPENED)
		(void)kv_alert("Islands", islands[e->data.w[2]], "OK", 0, 0);
}

/* --- grid --- */
enum { TEXT = 1 };
static const char *const lines[] = {
	"MODULE Kona;", "", "VAR cups: CARDINAL;", "", "BEGIN", "  cups := 12", "END Kona."
};
#define LINES (sizeof lines / sizeof *lines)
static const struct kv_widget grids[] = {
	/* The cursor: column 6 in state, line 5 in the place of text. */
	{TEXT, KV_GRID, KV_ROOT, ON | KV_BORDER | KV_FOCUSED, 8, 4, 220, 66, 6, 5, LINES, 0},
};

/** Each row: how many characters, then each with its colours. */
static void send_lines(uint16_t first, uint8_t count)
{
	uint8_t *p = block;
	const char *s;
	uint8_t i;

	for (i = 0; i < count; ++i) {
		s = lines[first + i];
		*p++ = strlen(s);
		for (; *s; ++s) {
			*p++ = *s;
			*p++ = *s >= '0' && *s <= '9' ? KV_COLOURS(4, 3) >> 8 : 0; /* red */
		}
	}
	(void)kv_rows(WINDOW, TEXT, first, count, block, p - block);
}

static void key(uint16_t k) { (void)k; }

static void grid_event(const struct kv_packet *e)
{
	uint8_t i;

	if (e->op == KV_NEED_ROWS) send_lines(e->data.w[2], e->data.b[3]);
	else if (e->op == KV_WIDGET && e->data.b[3] == KV_DOWN)
		(void)kv_cursor(WINDOW, TEXT, 1, e->data.w[2], e->data.w[3]);
	else if (e->op == KV_KEY)
		for (i = 0; i < e->data.b[3]; ++i)
			key(e->data.w[2 + i]); /* changes text and cursor */
}

/* --- matrix --- */
enum { PAD = 1 };
static const struct kv_widget matrices[] = {
	{PAD, KV_MATRIX, KV_ROOT, ON | KV_BORDER | KV_FOCUSED, 8, 6, 122, 57, 0, 1, KV_CELLS(4, 4), 5},
};
static const char pad_texts[] = "\0"
	"7\0" "8\0" "9\0" "/\0" "4\0" "5\0" "6\0" "*\0"
	"1\0" "2\0" "3\0" "-\0" "0\0" ".\0" "=\0" "+";

static char pressed;

static void matrix_event(const struct kv_packet *e)
{
	if (e->op == KV_WIDGET && e->data.b[2] == PAD && e->data.b[3] == KV_PRESSED)
		pressed = "789/456*123-0.=+"[e->data.w[2]];
}

/* --- image --- */
enum { PICTURE = 1, COLOURS };
#define WIDE 25u /* bytes of a row: 100 or 50 pixels */
static const struct kv_widget images[] = {
	{PICTURE, KV_IMAGE, KV_ROOT, ON | KV_BORDER, 8, 4, 104, 52, 0, 0, 50, 0},
	{COLOURS, KV_IMAGE, KV_ROOT, ON, 124, 4, 50, 48, KV_DEEP, 0, 48, 0},
};

static void send_pixels(uint8_t id, uint16_t first, uint8_t count)
{
	uint8_t *p = block;
	uint8_t i, row = first;

	for (; count; --count, ++row) {
		*p++ = WIDE;
		for (i = 0; i < WIDE; ++i)
			/* four pixels of 0 to 3, or two of 0 to 14 */
			*p++ = id == PICTURE ? ((row + i) >> 3 & 3u) * 0x55u : (row >> 3) * 0x11u;
		if (count > 1 && p + 1 + WIDE <= block + sizeof block) continue;
		(void)kv_rows(WINDOW, id, first, row + 1u - first, block, p - block);
		p = block;
		first = row + 1u;
	}
}

static void image_event(const struct kv_packet *e)
{
	if (e->op == KV_NEED_ROWS) send_pixels(e->data.b[2], e->data.w[2], e->data.b[3]);
}

/* --- menu --- */
enum { OPEN = 1, WRAP, QUIT };
static const char menus[] = "\2"
	"File\0" "\3"
	KV_ITEM("\1\0", "\0", KV_CTRL("\17"), "Open...")
	KV_LINE
	KV_ITEM("\3\0", "\0", KV_CTRL("\21"), "Quit")
	"View\0" "\1"
	KV_ITEM("\2\0", "\2", KV_NO_KEY, "Wrap lines");

static uint8_t wrap, done;

static void menu_event(const struct kv_packet *e)
{
	if (e->op != KV_MENU) return;
	switch (e->data.w[1]) {
	case WRAP:
		wrap ^= 1;
		(void)kv_item(WINDOW, WRAP, wrap ? KV_MARKED : 0);
		break;
	case QUIT:
		done = 1;
		break;
	}
}

/* --- dialogs --- */
static uint8_t save(void) { return 1; }
static void load(const char *file) { (void)file; }

static uint8_t may_close(void)
{
	switch (kv_alert("KEdit", "Save changes to MAIN.MOD\nbefore closing?",
			 "Yes", "No", "Cancel")) {
	case KV_ACCEPT: return save();
	case KV_DECLINE: return 1;
	}
	return 0; /* Cancel, or an error */
}

static void ask_name(void)
{
	static char user[21]; /* the proposal, and then the answer */

	if (kv_prompt("New player", "Your name", user, sizeof user - 1u) == KV_ACCEPT)
		(void)kv_text(WINDOW, STATUS, user);
}

static void ask_page(void)
{
	static const char *const pages[] = {"CP437  US", "CP850  Latin-1", "CP866  Cyrillic"};
	static uint8_t used;
	int rc = kv_choice("Code page", pages, 3, used);

	if (rc >= 0 && rc != KV_NO_CHOICE) used = rc;
}

static char path[KOS_PATH_MAX]; /* the last file is the next proposal */

static void ask_file(void)
{
	static char names[2048]; /* only for the time of the call */

	if (kv_file(KV_FILE_OPEN, "MOD DEF", path, names, sizeof names) == KV_ACCEPT)
		load(path); /* it is complete, for example /fs/SRC/MAIN.MOD */
}

static void copy_one(uint8_t n) { (void)n; (void)kos_wait_any(0, 0, 40u, 0); }

static void copy_all(void)
{
	uint8_t i;

	if (kv_progress_open("Copying", 20)) return;
	for (i = 0; i < 20; ++i) {
		copy_one(i);
		if (kv_progress(i + 1u, "MAIN.MOD")) break; /* Cancel, or an error */
	}
	kv_progress_close();
}

/* --- the program around them --- */
static const struct {
	uint16_t w, h;
	const char *title;
	void (*event)(const struct kv_packet *);
} frames[] = {
	{292, 82, "Panels", 0}, {276, 76, "Labels", 0}, {292, 42, "Buttons", button_event},
	{260, 60, "Tabs", tab_event}, {260, 60, "Toggles", toggle_event},
	{268, 40, "Input", input_event}, {184, 54, "Cycles", cycle_event},
	{232, 86, "Bars", bar_event}, {200, 84, "List", list_event}, {240, 88, "Grid", grid_event},
	{142, 82, "Matrix", matrix_event}, {190, 76, "Images", image_event},
	{320, 120, "Menus", menu_event}, {340, 130, "Program", 0},
};
#define PAGES 13u

static int begin(uint8_t n)
{
	uint8_t f = n < PAGES ? n : PAGES;

	(void)kv_close(window++);
	if (kv_create_flags(window, 80, 40, frames[f].w, frames[f].h, 0) ||
	    kv_title(window, frames[f].title)) return 1;
	switch (n) {
	case 0: if (PUT(panels, panel_texts)) return 1; break;
	case 1: if (PUT(labels, label_texts)) return 1; break;
	case 2: if (PUT(buttons, button_texts)) return 1; break;
	case 3: if (PUT(tabs, tab_texts)) return 1; break;
	case 4: if (PUT(toggles, toggle_texts)) return 1; break;
	case 5: if (PUT(inputs, input_texts)) return 1; break;
	case 6: if (PUT(cycles, cycle_texts)) return 1; break;
	case 7: if (PUT(bars, no_texts)) return 1; break;
	case 8: if (PUT(lists, no_texts)) return 1; break;
	case 9: if (PUT(grids, no_texts)) return 1; break;
	case 10: if (PUT(matrices, pad_texts)) return 1; break;
	case 11: if (PUT(images, no_texts)) return 1; break;
	case 12: if (kv_menu(WINDOW, menus, sizeof menus - 1u)) return 1; break;
	}
	if (kv_show(window)) return 1;
	switch (n) {
	case 0: progress(6); break;
	case 13: (void)may_close(); break;
	case 14: ask_name(); break;
	case 15: ask_page(); break;
	case 16: (void)strlcpy(path, "/fs/SRC", sizeof path); ask_file(); break;
	case 17: copy_all(); break;
	}
	return 0;
}

int main(void)
{
	struct kv_packet e;
	uint8_t now = 0;

	window = wrap = icons = 1;
	speed = 1;
	align = MIDDLE;
	volume = 8;
	chosen = 1;

	if (kv_connect(ZONE_PAGE)) return 1;
	if (kv_create_flags(window, 80, 40, 100, 40, 0) || kv_show(window)) return 2;
	while (kv_wait(0, 5) >= 0 && !done) {
		while (kv_event(&e) > 0)
			if (now && now <= PAGES && frames[now - 1].event) frames[now - 1].event(&e);
		if (page != now) {
			now = page;
			if (begin(now - 1u)) return 3 + now;
		}
	}
	return 0;
}
