/** The contents of a folder: reading, sorting, rows and sizes. */
#include "files.h"

#define BATCH 8u
static struct kos_ns_entry batch[BATCH];

static void take(struct window *w, uint8_t n)
{
	struct entry *e;
	uint8_t i;

	(void)vopen(&w->view);
	e = PAGE + w->count;
	for (i = 0; i < n; ++i, ++e) {
		if (w->count == ENTRIES) {
			w->more = 1;
			break;
		}
		memset(e, 0, sizeof *e);
		e->flags = batch[i].flags & KOS_NS_ENTRY_CONTAINER ? FOLDER | SIZE_KNOWN : 0;
		(void)strlcpy(e->name, batch[i].name, sizeof e->name);
		w->order[w->count] = w->count;
		++w->count;
	}
	(void)vclose(&w->view);
}

int folder_read(struct window *w)
{
	unsigned int cookie = 0;
	int n = list(w->path, &cookie, batch, BATCH);

	/* The end mark of an earlier listing can still be waiting. */
	if (!n) {
		cookie = 0;
		n = list(w->path, &cookie, batch, BATCH);
	}
	if (n < 0) return n;
	w->count = w->more = w->next = 0;
	w->parent = strchr(w->path + 1, '/') != 0;
	while (n > 0) {
		take(w, n);
		if (w->more) break;
		n = list(w->path, &cookie, batch, BATCH);
	}
	folder_sort(w);
	return n < 0 ? n : 0;
}

const char *ending(const char *name)
{
	const char *dot = strrchr(name, '.');

	return dot ? dot + 1 : "";
}

int compare(const char *a, const char *b)
{
	char x, y;

	do {
		x = *a++;
		y = *b++;
		if (x >= 'a' && x <= 'z') x -= 32;
		if (y >= 'a' && y <= 'z') y -= 32;
	} while (x && x == y);
	return (int)(uint8_t)x - (int)(uint8_t)y;
}

/** Folders come first in every order. The largest file leads by size. */
static uint8_t before(const struct entry *a, const struct entry *b, uint8_t by)
{
	int d = (int)(b->flags & FOLDER) - (int)(a->flags & FOLDER);

	if (!d && by == BY_SIZE && a->size != b->size) return a->size > b->size;
	if (!d && by == BY_KIND) d = compare(ending(a->name), ending(b->name));
	if (!d) d = compare(a->name, b->name);
	return d < 0;
}

/** Shell sort, on numbers only. */
void folder_sort(struct window *w)
{
	uint8_t gap, i, j, x;

	(void)vopen(&w->view);
	for (gap = w->count >> 1; gap; gap >>= 1)
		for (i = gap; i < w->count; ++i) {
			x = w->order[i];
			for (j = i; j >= gap && before(PAGE + x, PAGE + w->order[j - gap], w->sort);
			     j -= gap)
				w->order[j] = w->order[j - gap];
			w->order[j] = x;
		}
	(void)vclose(&w->view);
	w->next = 0;
}

uint8_t folder_entry(struct window *w, uint16_t row, struct entry *e)
{
	memset(e, 0, sizeof *e);
	row -= w->parent;
	if (row >= w->count) return 0;
	(void)vopen(&w->view);
	*e = PAGE[w->order[row]];
	(void)vclose(&w->view);
	return 1;
}

uint16_t folder_find(struct window *w, const char *name)
{
	uint8_t i;
	uint16_t row = KV_NO_ROW;

	(void)vopen(&w->view);
	for (i = 0; i < w->count; ++i)
		if (!compare(PAGE[w->order[i]].name, name)) {
			row = i + w->parent;
			break;
		}
	(void)vclose(&w->view);
	return row;
}

/** Columns: mark 2, name 26, size right at 38, kind from 41. */
#define SIZE_END 38u
#define KIND 41u
#define ROW (1u + KIND + 12u)
#define ROWS_EACH 12u
static uint8_t rows_text[ROWS_EACH * ROW];

static uint8_t *write_row(struct window *w, uint16_t row, uint8_t *to)
{
	struct entry e;
	char digits[12], *kind = (char *)to + 1 + KIND;
	uint8_t n, up = !folder_entry(w, row, &e);

	memset(to, ' ', ROW);
	if (e.flags & FOLDER) to[1] = 0x10;
	if (up) (void)put(e.name, "..");
	memcpy(to + 3, e.name, strlen(e.name));
	if (up) (void)put(kind, "Folder above");
	else if (e.flags & FOLDER) (void)put(kind, "Folder");
	else {
		if (e.flags & SIZE_KNOWN) {
			n = (uint8_t)(decimal(digits, e.size) - digits);
			memcpy(to + 1 + SIZE_END - n, digits, n);
		}
		(void)strlcpy(kind, ending(e.name), 6);
		if (!compare(kind, "EXE")) (void)put(kind, "Program");
		else if (!compare(kind, "APP")) (void)put(kind, "Application");
		else if (!compare(kind, "TTP")) (void)put(kind, "Command");
		else (void)put(kind + strlen(kind), *kind ? " file" : "File");
	}
	n = KIND + strlen(kind);
	*to = n;
	return to + 1 + n;
}

int folder_rows(struct window *w, uint16_t first, uint8_t rows)
{
	uint8_t *to;
	uint8_t n, i;
	uint16_t all = w->count + w->parent;
	int rc = 0;

	if (first >= all) return 0;
	if (rows > all - first) rows = all - first;
	for (; rows && !rc; rows -= n, first += n) {
		n = rows < ROWS_EACH ? rows : ROWS_EACH;
		to = rows_text;
		for (i = 0; i < n; ++i) to = write_row(w, first + i, to);
		rc = kv_rows(w->id, LIST, first, n, rows_text, to - rows_text);
	}
	return rc;
}

/** The card answers for one file at a time, so a few files make one turn. */
uint8_t folder_sizes(struct window *w)
{
	struct entry e;
	struct kfs_stat info;
	char path[KOS_PATH_MAX];
	uint8_t from = w->next, asked = 0, i;

	while (w->next < w->count && asked < 4) {
		i = w->next++;
		(void)folder_entry(w, i + w->parent, &e);
		if (e.flags & SIZE_KNOWN) {
			if (!asked) from = w->next;
			continue;
		}
		++asked;
		e.size = 0;
		if (join(path, w->path, e.name) && !stat(path, &info)) e.size = info.size;
		(void)vopen(&w->view);
		PAGE[w->order[i]].size = e.size;
		PAGE[w->order[i]].flags |= SIZE_KNOWN;
		(void)vclose(&w->view);
	}
	if (asked) (void)folder_rows(w, from + w->parent, w->next - from);
	if (w->next < w->count) return 1;
	if (asked && w->sort == BY_SIZE) window_sort(w, BY_SIZE);
	return 0;
}
