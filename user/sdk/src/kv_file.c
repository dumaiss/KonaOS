/** Choose a file or folder. The names of one folder lie in memory of the
 * program: packed from the front, the table of their rows from the back. */
#include "kv_dialog.h"
#include "kos/fs.h"

#define LIST 4u
#define NAME 5u
#define PLACE 6u
#define COLUMNS 48u
#define PLACE_ROOM 40u

static char folder[KOS_PATH_MAX], text[KOS_PATH_MAX];
static struct kos_ns_entry found; /* one at a time, to keep the memory small */
static char *memory;
static uint16_t room, count;
static uint8_t mode;
static const char *endings;
static uint16_t window;

/** A row is a byte, one for a folder, then the name. */
#define ROW(n) (*((char **)(memory + room) - 1 - (n)))

/** The card does not tell capitals from small letters. */
static char small(char c)
{
	return c >= 'A' && c <= 'Z' ? c + 32 : c;
}

static uint8_t before(const char *a, const char *b)
{
	char x, y;

	if (*a != *b) return *a > *b;
	do {
		x = small(*++a);
		y = small(*++b);
	} while (x && x == y);
	return (uint8_t)x < (uint8_t)y;
}

/** endings is "MOD DEF" or null for all. */
static uint8_t wanted(const char *name)
{
	const char *e = endings, *dot = strrchr(name, '.'), *p;

	if (!e || !*e) return 1;
	if (!dot) return 0;
	for (;;) {
		for (p = dot + 1; *p && small(*p) == small(*e); ++p) ++e;
		if (!*p && (!*e || *e == ' ')) return 1;
		while (*e && *e != ' ') ++e;
		if (!*e++) return 0;
	}
}

/** Add one name at its place. Return zero when the memory is full. */
static uint8_t add(char **free, uint8_t is_folder, const char *name)
{
	char *p = *free;
	uint16_t i, n = strlen(name) + 2u;

	if ((uint16_t)((char *)&ROW(count) - p) < n) return 0;
	*p = is_folder;
	memcpy(p + 1, name, n - 1u);
	*free = p + n;
	for (i = count++; i && before(p, ROW(i - 1)); --i) ROW(i) = ROW(i - 1);
	ROW(i) = p;
	return 1;
}

static int next(unsigned int *cookie)
{
	return list(folder, cookie, &found, 1);
}

/** Read the folder. A volume has none above it. */
static int fill(void)
{
	unsigned int cookie = 0;
	char *free = memory;
	uint8_t container;
	int n = next(&cookie);

	/* The end mark of an earlier listing can still be waiting. */
	if (!n) {
		cookie = 0;
		n = next(&cookie);
	}
	if (n < 0) return n;
	count = 0;
	if (strchr(folder + 1, '/')) (void)add(&free, 1, "..");
	for (; n > 0; n = next(&cookie)) {
		container = (found.flags & KOS_NS_ENTRY_CONTAINER) != 0;
		if (!container && (mode == KV_FILE_FOLDER || !wanted(found.name))) continue;
		if (!add(&free, container, found.name)) break;
	}
	return n < 0 ? n : 0;
}

/** Cut the last part off. A volume stays. */
static void up(char *path)
{
	char *slash = strrchr(path, '/');

	if (slash && slash != path) *slash = 0;
}

/** Make text the path of name. */
static uint8_t join(const char *name)
{
	static char part[KOS_PATH_MAX];

	(void)strlcpy(part, name, sizeof part);
	if (!strcmp(part, "..")) {
		(void)strlcpy(text, folder, sizeof text);
		up(text);
		return 1;
	}
	if (part[0] == '/') return strlcpy(text, part, sizeof text) < sizeof text;
	(void)strlcpy(text, folder, sizeof text);
	if (text[strlen(text) - 1u] != '/') (void)strlcat(text, "/", sizeof text);
	return strlcat(text, part, sizeof text) < sizeof text;
}

/** 1 for a folder, 0 for a file, negative without either. */
static int kind(struct kfs_stat *info)
{
	unsigned int cookie = 0;
	int rc = stat(text, info);

	if (!rc) return info->type == KFS_TYPE_DIR;
	/* A volume itself has no entry. */
	if (text[0] != '/' || strchr(text + 1, '/')) return rc;
	return list(text, &cookie, &found, 1) < 0 ? rc : 1;
}

static void send_rows(uint16_t first, uint8_t n)
{
	static char line[COLUMNS + 1];
	struct kfs_stat info;
	uint16_t size;
	uint8_t length, at;
	const char *name;

	for (; n && first < count; --n, ++first) {
		memset(line, ' ', sizeof line);
		line[0] = COLUMNS;
		name = ROW(first);
		length = strlen(name + 1);
		memcpy(line + 3, name + 1, length > 38u ? 38u : length);
		if (*name) {
			line[1] = 0x10;
			memcpy(line + COLUMNS - 3, "DIR", 3);
		} else if (join(name + 1) && !stat(text, &info)) {
			at = COLUMNS - 1;
			if (info.size >= 10000UL) {
				line[at--] = 'K';
				info.size = (info.size + 1023UL) >> 10;
			}
			size = info.size > 65535UL ? 65535u : (uint16_t)info.size;
			do {
				line[at--] = '0' + size % 10u;
				size /= 10u;
			} while (size);
		}
		if (kv_rows(window, LIST, first, 1, line, COLUMNS + 1u)) return;
	}
}

static void need(const struct kv_packet *e)
{
	send_rows(e->data.w[2], e->data.b[3]);
}

/** The end of a long path says more than its beginning. */
static const char *shown(void)
{
	static char s[PLACE_ROOM + 1];
	uint8_t n = strlen(folder);

	if (n <= PLACE_ROOM) return (const char *)folder;
	memcpy(s, "...", 3);
	memcpy(s + 3, folder + n - (PLACE_ROOM - 3u), PLACE_ROOM - 2u);
	return s;
}

/** Tell something above the dialog, whose own events are lost meanwhile. */
static int say(const char *title, const char *line, const char *accept, const char *cancel)
{
	struct kv_widget w;
	int rc = kv_alert(title, line, accept, 0, cancel);

	if (rc < 0) return rc;
	kv_d_rows = need;
	w.count = count;
	(void)kv_update(window, LIST, KV_COUNT | KV_FORGET, &w);
	return rc;
}

/** Show the folder in text. Keep the old one if that fails. */
static int go(void)
{
	static char old[KOS_PATH_MAX];
	struct kv_widget w;
	int rc;

	(void)strlcpy(old, folder, sizeof old);
	(void)strlcpy(folder, text, sizeof folder);
	rc = fill();
	if (rc < 0) {
		(void)strlcpy(folder, old, sizeof folder);
		(void)fill();
		rc = say("Folder", "This folder cannot be read.", "OK", 0);
		return rc < 0 ? rc : 0;
	}
	w.count = count;
	w.state = KV_NO_ROW;
	w.pos = 0;
	rc = kv_text(window, PLACE, shown());
	if (!rc) rc = kv_update(window, LIST, KV_COUNT | KV_FORGET | KV_POS | KV_STATE, &w);
	if (!rc && mode == KV_FILE_FOLDER) rc = kv_text(window, NAME, folder);
	else if (!rc && mode == KV_FILE_OPEN) rc = kv_text(window, NAME, "");
	return rc < 0 ? rc : 0;
}

/** The name in the field is meant. Return KV_ACCEPT if text is the answer,
 * zero if the dialog goes on. */
static int accept(uint16_t row)
{
	static char name[KOS_PATH_MAX];
	struct kfs_stat info;
	int rc = kv_get_text(window, NAME, name, sizeof name);

	if (rc < 0) return rc;
	if (!name[0]) {
		if (row >= count || !*ROW(row)) return 0;
		(void)strlcpy(name, ROW(row) + 1, sizeof name);
	}
	if (!join(name)) return say("Name", "This path is too long.", "OK", 0) < 0 ? -KOS_ESTALE : 0;
	rc = strlen(text);
	if (rc > 1 && text[rc - 1] == '/') text[rc - 1] = 0;
	rc = kind(&info);
	if (rc == 1) return mode == KV_FILE_FOLDER ? KV_ACCEPT : go();
	if (mode == KV_FILE_SAVE) {
		if (rc < 0) return KV_ACCEPT;
		kv_d_careful = 1;
		rc = say("Replace file?", "This file already exists.\nReplace it?", "Replace", "Cancel");
		if (rc < 0) return rc;
		/* The question has used neither text nor name. */
		return rc == KV_ACCEPT ? KV_ACCEPT : 0;
	}
	if (rc == 0 && mode == KV_FILE_OPEN) return KV_ACCEPT;
	rc = say("Not found", mode == KV_FILE_OPEN ? "There is no such file." :
		 "There is no such folder.", "OK", 0);
	return rc < 0 ? rc : 0;
}

/** A click fills the field, a double click opens. */
static int listed(const struct kv_packet *e, uint16_t *row)
{
	const char *p;
	int rc;

	if (e->data.b[3] != KV_CHANGED && e->data.b[3] != KV_OPENED) return 0;
	*row = e->data.w[2];
	if (*row >= count) return 0;
	p = ROW(*row);
	if (e->data.b[3] == KV_OPENED && *p) {
		*row = KV_NO_ROW;
		return join(p + 1) ? go() : 0;
	}
	if (mode == KV_FILE_FOLDER) {
		if (!join(p + 1)) return 0;
		rc = kv_text(window, NAME, text);
	} else rc = *p ? 0 : kv_text(window, NAME, p + 1);
	if (rc < 0) return rc;
	return e->data.b[3] == KV_OPENED ? accept(*row) : 0;
}

static int answer(void)
{
	struct kv_packet e;
	uint16_t row = KV_NO_ROW;
	int rc;

	for (;;) {
		while ((rc = kv_event(&e)) > 0) {
			if (e.op == KV_WIDGET && e.data.w[0] == window && e.data.b[2] == LIST)
				rc = listed(&e, &row);
			else {
				rc = kv_d_event(window, &e);
				if (rc == KV_ACCEPT) rc = accept(row);
			}
			if (rc) return rc;
		}
		if (rc < 0) return rc;
		rc = kv_wait(0, KOS_FOREVER);
		if (rc < 0) return rc;
	}
}

int kv_file(uint8_t how, const char *filter, char *path, void *work, uint16_t bytes)
{
	static const char *const titles[] = { "Open", "Save as", "Choose folder" };
	static const char *const accepts[] = { "Open", "Save", "Choose" };
	struct kfs_stat info;
	struct kv_widget *w;
	const char *name = "";
	int rc;

	if (how > KV_FILE_FOLDER || bytes < 256u) return -KOS_EINVAL;
	mode = how;
	endings = how == KV_FILE_FOLDER ? 0 : filter;
	memory = work;
	room = bytes;
	/* The proposal is a folder, or a file whose folder comes first. */
	(void)strlcpy(folder, "/fs", sizeof folder);
	(void)join(path);
	if (path[0] && kind(&info) != 1) {
		name = strrchr(path, '/');
		name = name ? name + 1 : path;
		up(text);
	}
	if (path[0]) (void)strlcpy(folder, text, sizeof folder);
	if (fill() < 0) {
		(void)strlcpy(folder, "/fs", sizeof folder);
		rc = fill();
		if (rc < 0) return rc;
	}
	kv_d_begin();
	(void)kv_d_add(KV_LABEL, PLACE, KV_D_EDGE, 6, 240, 8, shown(), PLACE_ROOM);
	(void)strlcpy(text, how == KV_FILE_FOLDER ? "Folders only" :
		      endings && *endings ? "Only " : "All files", sizeof text);
	if (endings) (void)strlcat(text, endings, 20);
	w = kv_d_add(KV_LABEL, 0, 252, 7, KV_RIGHT(KV_D_EDGE), 6, text, 0);
	w->flags |= KV_SMALL;
	w->state = KV_ALIGN_RIGHT;
	w = kv_d_add(KV_LIST, LIST, KV_D_EDGE, 18, KV_RIGHT(KV_D_EDGE), 72, 0, 0);
	w->flags |= KV_BORDER;
	w->count = count;
	w->state = KV_NO_ROW;
	if (how != KV_FILE_SAVE) w->flags |= KV_FOCUSED;
	(void)kv_d_add(KV_LABEL, 0, KV_D_EDGE, 99, 40, 8, how == KV_FILE_FOLDER ? "Folder" : "Name", 0);
	w = kv_d_add(KV_INPUT, NAME, 56, 97, KV_RIGHT(KV_D_EDGE), 12,
		     how == KV_FILE_FOLDER ? (const char *)folder : name, KOS_PATH_MAX - 1);
	if (!w) return -KOS_EINVAL;
	if (how == KV_FILE_SAVE) {
		w->flags |= KV_FOCUSED;
		w->state = KV_SELECTED;
	}
	w->pos = 255;
	w = kv_d_button(KV_ACCEPT, 0, accepts[how]);
	if (!w || !kv_d_button(KV_CANCEL, 1, "Cancel")) return -KOS_EINVAL;
	w->flags |= KV_DEFAULT;
	kv_d_rows = need;
	rc = kv_d_open(titles[how], 328, 141, KV_MODAL, &window);
	if (rc) return rc;
	rc = answer();
	(void)kv_close(window);
	if (rc == KV_ACCEPT) (void)strlcpy(path, text, KOS_PATH_MAX);
	return rc;
}
