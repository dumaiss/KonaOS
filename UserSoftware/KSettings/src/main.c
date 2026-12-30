/** Settings: which program opens which kind of document.
 *
 * Each line is one setting "open.TXT" in the flash of the machine. The file
 * browser reads it when the user opens a document. */
#include "kos.h"
#include "kos/desktop.h"
#include "kos/key.h"
#include "zones.h"

#define WINDOW 1u
#define SHOWN (KV_VISIBLE | KV_ENABLED)
#define MOST KOS_SETTING_COUNT_MAX
#define ENDING 4u /* three characters and a zero */
enum { LIST = 1, ADD, CHANGE, REMOVE };

static char ending[MOST][ENDING];
static uint8_t count;
static uint16_t row; /* selected, or KV_NO_ROW */
static char name[KOS_SETTING_NAME_MAX + 1u], path[KOS_PATH_MAX];
static char memory[1024]; /* for the file dialog */
/* Rows can be wanted while a dialog is open, so they have their own memory. */
static char row_name[KOS_SETTING_NAME_MAX + 1u], row_path[KOS_SETTING_VALUE_MAX + 1u];
static char text[480];

#define HEAD "Documents open with these programs"
#define NAMES "  Ending  Program"
static const struct {
	struct kv_widget w[6];
	char none, head[sizeof HEAD], names[sizeof NAMES], add[7], change[10], remove[7];
} contents = {
	{{0, KV_LABEL, KV_ROOT, SHOWN, 8, 6, KV_RIGHT(8), 8, 0, 1, 0, 0},
	 {0, KV_LABEL, KV_ROOT, SHOWN | KV_SMALL, 8, 18, KV_RIGHT(8), 7, KV_COLOURS(1, 3),
	  1 + sizeof HEAD, 0, 0},
	 {LIST, KV_LIST, KV_ROOT, SHOWN | KV_BORDER | KV_SMALL | KV_FOCUSED, 8, 27, KV_RIGHT(8),
	  KV_BOTTOM(24), KV_NO_ROW, 0, 0, 0},
	 {ADD, KV_BUTTON, KV_ROOT, SHOWN, 8, KV_BOTTOM(20), 72, 15, 0,
	  1 + sizeof HEAD + sizeof NAMES, 0, 0},
	 {CHANGE, KV_BUTTON, KV_ROOT, KV_VISIBLE, 88, KV_BOTTOM(20), 72, 15, 0,
	  8 + sizeof HEAD + sizeof NAMES, 0, 0},
	 {REMOVE, KV_BUTTON, KV_ROOT, KV_VISIBLE, 168, KV_BOTTOM(20), 72, 15, 0,
	  18 + sizeof HEAD + sizeof NAMES, 0, 0}},
	0, HEAD, NAMES, "Add...", "Change...", "Remove"
};

static const char menus[] = "\1"
	"Settings\0" "\5"
	KV_ITEM("\2\0", "\0", KV_CTRL("\16"), "Add...")
	KV_ITEM("\3\0", "\0", KV_CTRL("\17"), "Change...")
	KV_ITEM("\4\0", "\0", KV_CTRL("\4"), "Remove...")
	KV_LINE
	KV_ITEM("\1\0", "\0", KV_CTRL("\21"), "Close");

static char *put(char *to, const char *from)
{
	while ((*to = *from++)) ++to;
	return to;
}

/** Read all endings, in alphabetical order. */
static void learn(void)
{
	uint8_t i, at;

	count = 0;
	for (i = 0; !setting_name(i, name); ++i) {
		if (strncmp(name, "open.", 5) || strlen(name) >= 5 + ENDING) continue;
		for (at = count; at && strcmp(ending[at - 1], name + 5) > 0; --at)
			memcpy(ending[at], ending[at - 1], ENDING);
		(void)put(ending[at], name + 5);
		++count;
	}
}

/** Name of the setting in a row. */
static void name_row(char *to, uint8_t i)
{
	(void)put(put(to, "open."), ending[i]);
}

/** Hand over rows, as many at a time as fit in text. */
static void send(uint16_t first, uint8_t n)
{
	uint8_t part;
	char *to;
	int n_path;

	for (; n && first < count; first += part, n -= part) {
		to = text;
		for (part = 0; part < n && first + part < count &&
		     to + 11 + KOS_SETTING_VALUE_MAX < text + sizeof text; ++part) {
			name_row(row_name, first + part);
			n_path = setting_get(row_name, row_path, KOS_SETTING_VALUE_MAX);
			row_path[n_path > 0 ? n_path : 0] = 0;
			memset(to + 1, ' ', 10);
			memcpy(to + 3, ending[first + part], strlen(ending[first + part]));
			*to = 10 + strlen(row_path);
			to = put(to + 11, row_path);
		}
		if (kv_rows(WINDOW, LIST, first, part, text, to - text)) return;
	}
}

/** After a change: the list, and which buttons can be used. select is an
 * ending or null. */
static void show(const char *select)
{
	struct kv_widget v;
	uint8_t i;

	learn();
	row = KV_NO_ROW;
	for (i = 0; select && i < count; ++i)
		if (!strcmp(ending[i], select)) row = i;
	v.count = count;
	v.state = row;
	v.pos = row != KV_NO_ROW && row > 8 ? row - 8 : 0;
	(void)kv_update(WINDOW, LIST, KV_COUNT | KV_POS | KV_FORGET, &v);
	(void)kv_update(WINDOW, LIST, KV_STATE, &v);
}

static void buttons(void)
{
	struct kv_widget v;
	uint8_t any = row < count;

	v.flags = any ? SHOWN : KV_VISIBLE;
	(void)kv_update(WINDOW, CHANGE, KV_FLAGS, &v);
	(void)kv_update(WINDOW, REMOVE, KV_FLAGS, &v);
	(void)kv_item(WINDOW, CHANGE, any ? 0 : KV_GRAY);
	(void)kv_item(WINDOW, REMOVE, any ? 0 : KV_GRAY);
}

static void failed(int rc)
{
	(void)kv_alert("Settings", rc == -KOS_ENOSPC ? "There is no room for more settings."
			: "The flash did not take the change.", "OK", 0, 0);
}

/** Choose the program for the ending in name, and keep it. */
static void choose(void)
{
	static char select[ENDING];
	int rc = setting_get(name, path, KOS_SETTING_VALUE_MAX);

	if (rc > 0) path[rc] = 0;
	else (void)put(path, "/fs");
	(void)put(select, name + 5);
	if (kv_file(KV_FILE_OPEN, "EXE APP", path, memory, sizeof memory) != KV_ACCEPT) return;
	rc = strlen(path);
	if (rc > KOS_SETTING_VALUE_MAX) {
		(void)kv_alert("Settings", "This path is longer than 64 characters.", "OK", 0, 0);
		return;
	}
	(void)put(put(name, "open."), select);
	rc = setting_set(name, path, rc);
	if (rc) failed(rc);
	show(select);
}

static void add(void)
{
	static char typed[6];

	typed[0] = '.';
	typed[1] = 0;
	if (kv_prompt("Add", "Ending of the documents, such as .TXT", typed + 1, 4) != KV_ACCEPT) return;
	if (strchr(typed, ' ') || strchr(typed, '/') || setting_opener(typed, name)) {
		(void)kv_alert("Add", "An ending has 1 to 3 characters.", "OK", 0, 0);
		return;
	}
	if (!strcmp(name + 5, "EXE") || !strcmp(name + 5, "APP")) {
		(void)kv_alert("Add", "These are programs. They open by themselves.", "OK", 0, 0);
		return;
	}
	choose();
}

static void remove_row(void)
{
	static char question[48];
	int rc;

	name_row(name, (uint8_t)row);
	(void)put(put(put(question, "Forget the program for ."), name + 5), "?");
	if (kv_alert("Remove", question, "Remove", 0, "Cancel") != KV_ACCEPT) return;
	rc = setting_delete(name);
	if (rc) failed(rc);
	show(0);
}

/** What may also arrive while a dialog is open. */
static void others(const struct kv_packet *p)
{
	if (p->data.w[0] != WINDOW) return;
	if (p->op == KV_NEED_ROWS) send(p->data.w[2], p->data.b[3]);
	else if (p->op == KV_WIDGET && p->data.b[2] == LIST && p->data.b[3] != KV_RIGHT_CLICK)
		row = p->data.w[2];
}

static void command(uint8_t what)
{
	if (what == ADD) add();
	else if (row >= count) return;
	else if (what == CHANGE) {
		name_row(name, (uint8_t)row);
		choose();
	} else if (what == REMOVE) remove_row();
	buttons();
}

/** Return one when the window has been closed. */
static uint8_t handle(const struct kv_packet *p)
{
	uint8_t i;

	others(p);
	if (p->data.w[0] != WINDOW) return 0;
	switch (p->op) {
	case KV_CLOSE_REQUEST: return 1;
	case KV_MENU:
		if (p->data.b[2] == 1) return 1;
		command(p->data.b[2]);
		break;
	case KV_WIDGET:
		if (p->data.b[2] != LIST) command(p->data.b[2]);
		else if (p->data.b[3] == KV_OPENED) command(CHANGE);
		else buttons();
		break;
	case KV_KEY:
		for (i = 0; i < p->data.b[3]; ++i)
			if (p->data.w[2 + i] == KEY_DELETE) command(REMOVE);
		break;
	}
	return 0;
}

int main(void)
{
	struct kv_packet p;
	int rc = kv_connect(ZONE_PAGE);

	if (rc) return rc == -KOS_EHELD ? KV_RESTART : 1;
	kv_others = others;
	if (kv_create_flags(WINDOW, 90, 34, 330, 150, KV_SIZABLE) || kv_title(WINDOW, "Settings") ||
	    kv_widgets(WINDOW, &contents, sizeof contents, 6) ||
	    kv_menu(WINDOW, menus, sizeof menus - 1))
		return 2;
	show(0);
	buttons();
	(void)kv_show(WINDOW);
	for (;;) {
		while ((rc = kv_event(&p)) > 0)
			if (handle(&p)) return 0;
		if (rc < 0 || kv_wait(0, KOS_FOREVER) < 0) return 0;
	}
}
