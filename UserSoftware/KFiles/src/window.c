/** The windows and what they contain. */
#include "files.h"

struct window window[WINDOWS];
struct window *front;
static uint16_t number;

/** The numbers are octal and match the commands in files.h. */
static const char menus[] = "\2"
	"File\0" "\14"
	KV_ITEM("\1\0", "\0", KV_CTRL("\17"), "Open")
	KV_ITEM("\2\0", "\0", KV_CTRL("\1"), "Open with Arguments...")
	KV_ITEM("\3\0", "\0", KV_CTRL("\16"), "Open in New Window")
	KV_ITEM("\4\0", "\0", KV_CTRL("\25"), "Folder Above")
	KV_LINE
	KV_ITEM("\5\0", "\0", KV_NO_KEY, "New Folder...")
	KV_ITEM("\6\0", "\0", KV_NO_KEY, "Rename...")
	KV_ITEM("\7\0", "\0", KV_CTRL("\3"), "Copy File...")
	KV_ITEM("\10\0", "\0", KV_CTRL("\4"), "Delete...")
	KV_ITEM("\11\0", "\0", KV_CTRL("\11"), "Information...")
	KV_LINE
	KV_ITEM("\16\0", "\0", KV_NO_KEY, "Close")
	"View\0" "\5"
	KV_ITEM("\12\0", "\2", KV_NO_KEY, "By Name")
	KV_ITEM("\13\0", "\0", KV_NO_KEY, "By Size")
	KV_ITEM("\14\0", "\0", KV_NO_KEY, "By Kind")
	KV_LINE
	KV_ITEM("\15\0", "\0", "\45\1", "Read Again"); /* F5 */

#define SHOWN (KV_VISIBLE | KV_ENABLED)
#define INFO_ROOM 48u
#define HEADS "  Name                              Size   Kind"
static const struct {
	struct kv_widget w[4];
	char none, info[INFO_ROOM + 1], heads[sizeof HEADS];
} contents = {
	{{INFO, KV_LABEL, KV_ROOT, SHOWN, 6, 2, KV_RIGHT(6), 8, 0, 1, INFO_ROOM, 0},
	 {0, KV_PANEL, KV_ROOT, SHOWN, 0, 12, KV_RIGHT(0), 1, KV_COLOURS(0, 1), 0, 0, 0},
	 {0, KV_LABEL, KV_ROOT, SHOWN | KV_SMALL, 4, 14, KV_RIGHT(12), 7, KV_COLOURS(1, 3),
	  2 + INFO_ROOM, 0, 0},
	 {LIST, KV_LIST, KV_ROOT, SHOWN | KV_SMALL | KV_FOCUSED, 0, 22, KV_RIGHT(0), KV_BOTTOM(0),
	  KV_NO_ROW, 0, 0, 0}},
	0, "", HEADS
};

struct window *window_find(uint16_t id)
{
	struct window *w;

	for (w = window; w < window + WINDOWS; ++w)
		if (w->id && w->id == id) return w;
	return 0;
}

/** Everything that depends on the folder, but not its rows. */
static void show_state(struct window *w)
{
	struct kv_widget v;
	char line[INFO_ROOM + 1], *p;
	uint8_t n = strlen(w->path);

	/* The end of a long path says more than its beginning. */
	(void)kv_title(w->id, n > KV_TITLE_MAX ? w->path + (n - KV_TITLE_MAX) : w->path);
	p = line;
	if (w->more) {
		(void)put(p, "The first ");
		p += 10;
	}
	p = decimal(p, w->count);
	(void)put(p, w->count == 1 ? " item" : " items");
	if (!strncmp(w->path, "/system", 7)) (void)put(p + strlen(p), ", read-only");
	(void)kv_text(w->id, INFO, line);
	v.count = w->count + w->parent;
	v.state = w->row;
	v.pos = w->row != KV_NO_ROW && w->row > 8 ? w->row - 8 : 0;
	(void)kv_update(w->id, LIST, KV_COUNT | KV_POS | KV_FORGET, &v);
	(void)kv_update(w->id, LIST, KV_STATE, &v);
}

static void discard(struct window *w)
{
	if (w->view.ptr) (void)vfree(&w->view);
	if (w->memory > 0) (void)xfree(w->memory);
	memset(w, 0, sizeof *w);
	if (front == w) front = 0;
}

void window_close(struct window *w)
{
	struct window *k;

	(void)kv_close(w->id);
	discard(w);
	for (k = window; !front && k < window + WINDOWS; ++k)
		if (k->id) front = k;
}

/** Create a window with its memory. Return zero or an error. */
static int create(struct window *w)
{
	uint8_t n = (uint8_t)(w - window);
	uint16_t id = ++number;
	int rc;

	memset(w, 0, sizeof *w);
	w->sort = BY_NAME;
	w->row = KV_NO_ROW;
	w->memory = xalloc(KOS_XMEM_SLOT_SIZE, KOS_XMEM_FLAG_NONE);
	if (w->memory < 0) return w->memory;
	rc = xview(w->memory, 0, KOS_XMEM_SLOT_SIZE, ZONE_PAGE, &w->view);
	if (rc) return rc;
	rc = kv_create_flags(id, 24 + 20 * n, 20 + 10 * n, 300, 152, KV_SIZABLE);
	if (rc) return rc;
	w->id = id;
	rc = kv_widgets(id, &contents, sizeof contents, 4);
	return rc ? rc : kv_menu(id, menus, sizeof menus - 1);
}

/** Read w->path. On failure put the old path back and say why. */
static uint8_t enter(struct window *w, const char *path)
{
	char old[KOS_PATH_MAX];
	int rc;

	(void)put(old, w->path);
	(void)strlcpy(w->path, path, sizeof w->path);
	rc = folder_read(w);
	if (!rc) return 1;
	(void)put(w->path, old);
	tell("This folder cannot be read", path, reason(rc));
	return 0;
}

void window_folder(const char *path)
{
	struct window *w, *room = 0;
	int rc = 0;

	for (w = window; w < window + WINDOWS; ++w) {
		if (!w->id) {
			if (!room) room = w;
		} else if (!compare(w->path, path)) {
			window_refresh(w, 0);
			(void)kv_show(w->id);
			return;
		}
	}
	if (room) {
		rc = create(room);
		if (!rc) {
			if (enter(room, path)) {
				show_state(room);
				(void)kv_show(room->id);
				front = room;
			} else window_close(room);
			return;
		}
		if (room->id) (void)kv_close(room->id);
		discard(room);
	}
	if (front) {
		window_go(front, path, 0);
		(void)kv_show(front->id);
	} else tell("Files", path, "There is no room for one more window.");
}

void window_go(struct window *w, const char *path, const char *selected)
{
	if (!enter(w, path)) return;
	w->row = selected ? folder_find(w, selected) : KV_NO_ROW;
	show_state(w);
}

void window_refresh(struct window *w, const char *select)
{
	struct entry e;
	char path[KOS_PATH_MAX];
	uint8_t any = folder_entry(w, w->row, &e);

	(void)put(path, w->path);
	window_go(w, path, select ? select : any ? (const char *)e.name : 0);
}

void window_sort(struct window *w, uint8_t by)
{
	struct entry e;
	uint8_t any = folder_entry(w, w->row, &e);

	if (by != w->sort) {
		(void)kv_item(w->id, w->sort, 0);
		(void)kv_item(w->id, by, KV_MARKED);
		w->sort = by;
	}
	folder_sort(w);
	if (any) w->row = folder_find(w, e.name);
	show_state(w);
}
