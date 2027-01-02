/** A small text editor: what a program does with a KV_GRID. The desktop
 * shows characters, colours and the cursor. Keys, the mouse and the text
 * belong to the program. */
#include "gallery.h"
#include "kos/key.h"
#include "kos/clip.h"

#define GRID 1u
#define PLACE 2u
#define COLUMNS 72u
#define LINES 60u
#define WORD (KV_COLOURS(5, 3) >> 8)   /* capitals */
#define NUMBER (KV_COLOURS(4, 3) >> 8)
#define CHOSEN (KV_COLOURS(3, 0) >> 8)

static const struct item items[] = {
	{{GRID, KV_GRID, KV_ROOT, SHOWN | KV_BORDER | KV_FOCUSED, 4, 2, KV_RIGHT(4), KV_BOTTOM(12),
	  0, 0, LINES, 0}, 0},
	{{PLACE, KV_LABEL, KV_ROOT, SHOWN, 8, KV_BOTTOM(10), KV_RIGHT(8), 8, 0, 0, 40, 0},
	 "Type, or drag with the mouse"},
};

enum { CUT = 1, COPY, PASTE, ALL };
static const char menus[] = "\1"
	"Edit\0" "\5"
	KV_ITEM("\1\0", "\0", KV_CTRL("\30"), "Cut")
	KV_ITEM("\2\0", "\0", KV_CTRL("\3"), "Copy")
	KV_ITEM("\3\0", "\0", KV_CTRL("\26"), "Paste")
	KV_LINE
	KV_ITEM("\4\0", "\0", KV_CTRL("\1"), "Select all");

static char lines[LINES][COLUMNS + 1];
static uint8_t column, line;
static uint8_t from_column, from_line; /* the other end of the selection */
static uint8_t seen;                   /* lines of a page */
static uint8_t quiet;                  /* a paste shows its result at the end */
static uint8_t typed;                  /* the line with the cursor is not up to date */

static const char *const sample[] = {
	"MODULE Kona;", "", "IMPORT InOut;", "", "VAR cups : CARDINAL;", "", "BEGIN",
	"  FOR cups := 1 TO 12 DO", "    InOut.WriteCard(cups, 4);",
	"    InOut.WriteString(\" cups of coffee\");", "    InOut.WriteLn", "  END", "END Kona."
};

static uint8_t part_of_word(char c)
{
	return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

static uint8_t is_chosen(uint8_t l, uint8_t c)
{
	uint16_t a = from_line * 256u + from_column, b = line * 256u + column, at = l * 256u + c;

	return a < b ? at >= a && at < b : at >= b && at < a;
}

/** A row is the number of its characters, then each with its colours. */
static uint8_t *grid_row(uint8_t *to, uint8_t l)
{
	const char *s = lines[l], *p;
	uint8_t c, colour = 0, n = strlen(s);

	*to++ = n;
	for (c = 0; c < n; ++c) {
		if (!c || !part_of_word(s[c - 1]) || !part_of_word(s[c])) {
			colour = 0;
			if (s[c] >= '0' && s[c] <= '9') colour = NUMBER;
			for (p = s + c; *p >= 'A' && *p <= 'Z'; ++p) ;
			if (p > s + c + 1 && !part_of_word(*p)) colour = WORD;
		}
		*to++ = s[c];
		*to++ = is_chosen(l, c) ? CHOSEN : colour;
	}
	return to;
}

static void show(uint8_t first, uint8_t count)
{
	uint8_t *p;
	uint8_t n, i;

	if (quiet) return;
	for (; count && first < LINES; count -= n, first += n) {
		n = count < 5u ? count : 5u;
		if (n > LINES - first) n = count = LINES - first;
		for (p = block, i = 0; i < n; ++i) p = grid_row(p, first + i);
		if (kv_rows(EDITOR, GRID, first, n, block, p - block)) return;
	}
}

static void place(void)
{
	static char text[41];
	char *p = text;

	p += strlcpy(p, "Line", 10);
	p = number(p, line + 1u, 3);
	p += strlcpy(p, "  Column", 10);
	*number(p, column + 1u, 3) = 0;
	(void)kv_text(EDITOR, PLACE, text);
}

/** Of these lines, those that may be visible: a page around the cursor. */
static void show_near(uint8_t first, uint8_t last)
{
	if (line > seen && first < line - seen) first = line - seen;
	if (last > line + seen) last = line + seen;
	if (first <= last) show(first, last - first + 1u);
}

/** Move the cursor. keep leaves the other end of the selection where it is.
 * Only the lines that look different are sent. */
static void move(uint8_t l, uint8_t c, uint8_t keep)
{
	uint8_t old = line, first, last;

	first = from_line < line ? from_line : line;
	last = from_line < line ? line : from_line;
	if (l >= LINES) l = LINES - 1u;
	if (c > strlen(lines[l])) c = strlen(lines[l]);
	if (!keep && (from_line != line || from_column != column)) {
		line = from_line = l;
		column = from_column = c;
		show_near(first, last);
	}
	line = l;
	column = c;
	if (!keep) {
		from_line = l;
		from_column = c;
	} else show_near(old < l ? old : l, old < l ? l : old);
	if (!quiet) (void)kv_cursor(EDITOR, GRID, 1, column, line);
}

/** After a change of more than one line: first the cursor, which can scroll,
 * then all from here on that may be visible. */
static void show_from(uint8_t first)
{
	quiet = 0;
	(void)kv_cursor(EDITOR, GRID, 1, column, line);
	show_near(first, LINES - 1u);
}

/** Bring both ends of the selection into order: from first, then the cursor.
 * Return zero if nothing is selected. */
static uint8_t ordered(void)
{
	uint8_t l = line, c = column;

	if (l == from_line && c == from_column) return 0;
	if (l < from_line || (l == from_line && c < from_column)) {
		line = from_line;
		column = from_column;
		from_line = l;
		from_column = c;
	}
	return 1;
}

/** Delete the selection. Return zero without one, or if the rest of the last
 * line has no room behind the first one. */
static uint8_t erase(void)
{
	const char *rest;
	uint8_t gone, n;

	if (!ordered()) return 0;
	rest = lines[line] + column;
	n = strlen(rest);
	if (from_column + n > COLUMNS) return 0;
	gone = line - from_line;
	memmove(lines[from_line] + from_column, rest, n + 1u);
	if (gone) {
		memmove(lines[from_line + 1], lines[line + 1], (LINES - 1u - line) * (COLUMNS + 1u));
		memset(lines[LINES - gone], 0, gone * (COLUMNS + 1u));
	}
	line = from_line;
	column = from_column;
	if (quiet) return 1;
	if (gone) show_from(line);
	else {
		show(line, 1);
		(void)kv_cursor(EDITOR, GRID, 1, column, line);
	}
	return 1;
}

/** Copy the selection. The text is collected in block, because every call of
 * the clipboard takes time. The cursor stays. */
static void copy(void)
{
	uint8_t l, c, n, was_line = line, was_column = column;
	uint16_t at = 0, used = 0;

	if (!ordered()) return;
	for (l = from_line, c = from_column; l <= line; ++l, c = 0) {
		if (used > sizeof block - COLUMNS - 1u) {
			if (clip_write(at, block, used)) break;
			at += used;
			used = 0;
		}
		n = (l == line ? column : strlen(lines[l])) - c;
		memcpy(block + used, lines[l] + c, n);
		used += n;
		if (l != line) block[used++] = '\n';
	}
	if (l > line) (void)clip_write(at, block, used);
	if (line != was_line || column != was_column) {
		from_line = line;
		from_column = column;
		line = was_line;
		column = was_column;
	}
}

static void type(char c)
{
	char *s;
	uint8_t n;

	(void)erase();
	s = lines[line];
	n = strlen(s);
	if (n == COLUMNS) return;
	s += column;
	n -= column;
	memmove(s + 1, s, n + 1u);
	*s = c;
	from_line = line;
	from_column = ++column;
	if (!quiet) typed = 1;
}

/** The line with the cursor, after all keys that have come. As long as letters
 * only go in here, the desktop shows the next ones itself, at once. */
static void show_typed(void)
{
	uint8_t room = COLUMNS - strlen(lines[line]);

	typed = 0;
	if (line != from_line || column != from_column) room = 0;
	(void)grid_row(block, line);
	if (kv_line(EDITOR, GRID, room, column, line, block) != KV_UNSUPPORTED) return;
	show(line, 1); /* an older desktop */
	(void)kv_cursor(EDITOR, GRID, 1, column, line);
}

/** Split a line, or join it with the one above. The last line gets lost. */
static void split(void)
{
	(void)erase();
	if (line == LINES - 1u) return;
	memmove(lines[line + 1], lines[line], (LINES - 1u - line) * (COLUMNS + 1u));
	(void)strlcpy(lines[line + 1], lines[line] + column, COLUMNS + 1u);
	lines[line][column] = 0;
	show(line, seen + 1u);
	move(line + 1u, 0, 0);
}

static void back(void)
{
	char *s = lines[line];
	uint8_t n;

	if (erase()) return;
	if (column) {
		s += column;
		memmove(s - 1, s, strlen(s) + 1u);
		show(line, 1);
		move(line, column - 1u, 0);
		return;
	}
	if (!line) return;
	n = strlen(s - COLUMNS - 1);
	if (n + strlen(s) > COLUMNS) return;
	(void)strlcpy(s - COLUMNS - 1 + n, s, COLUMNS + 1u - n);
	memmove(s, s + COLUMNS + 1, (LINES - 1u - line) * (COLUMNS + 1u));
	lines[LINES - 1u][0] = 0;
	show(line - 1u, seen + 1u);
	move(line - 1u, n, 0);
}

/** Control characters other than the end of a line are left out. A line that
 * is too long goes on in the next one. */
static void paste(void)
{
	uint16_t at = 0;
	int n;
	const uint8_t *p;
	uint8_t first;

	if (clip_length() <= 0) return;
	quiet = 1; /* and nothing else needs block */
	(void)erase();
	first = line;
	while ((n = clip_read(at, block, sizeof block)) > 0) {
		at += n;
		for (p = block; n--; ++p) {
			if (*p == '\n') {
				if (line == LINES - 1u) goto full;
				split();
			} else if (*p == '\t' || *p >= 32u) {
				if (strlen(lines[line]) == COLUMNS) split();
				type(*p == '\t' ? ' ' : *p);
			}
		}
	}
full:
	show_from(first);
}

static void edit(uint8_t command)
{
	switch (command) {
	case CUT:
		copy();
		(void)erase();
		break;
	case COPY: copy(); break;
	case PASTE: paste(); break;
	case ALL:
		move(0, 0, 0);
		move(LINES - 1u, 255, 1);
		break;
	}
}

static void key(uint16_t k)
{
	uint8_t n = strlen(lines[line]);

	switch (k) {
	case KEY_LEFT:
		if (column) move(line, column - 1u, 0);
		else if (line) move(line - 1u, 255, 0);
		break;
	case KEY_RIGHT:
		if (column < n) move(line, column + 1u, 0);
		else move(line + 1u, 0, 0);
		break;
	case KEY_UP: move(line ? line - 1u : 0, column, 0); break;
	case KEY_DOWN: move(line + 1u, column, 0); break;
	case KEY_PGUP: move(line > seen ? line - seen : 0, column, 0); break;
	case KEY_PGDN: move(line + seen, column, 0); break;
	case KEY_HOME: move(line, 0, 0); break;
	case KEY_END: move(line, n, 0); break;
	case '\r': split(); break;
	case '\t': do type(' '); while (column & 1u); break;
	case 8: case 127: back(); break;
	default:
		if (k >= 32u && k < 256u) type(k);
	}
}

/** A double click selects a word. */
static void word(uint8_t l, uint8_t c)
{
	const char *s = lines[l];
	uint8_t n = strlen(s), end = c;

	while (c && c <= n && part_of_word(s[c - 1])) --c;
	while (end < n && part_of_word(s[end])) ++end;
	move(l, c, 0);
	move(l, end, 1);
}

void editor_event(const struct kv_packet *e)
{
	uint8_t c = e->data.w[2] > COLUMNS ? COLUMNS : e->data.w[2], i;

	switch (e->op) {
	case KV_CLOSE_REQUEST: (void)kv_close(EDITOR); return;
	case KV_NEED_ROWS: show(e->data.w[2], e->data.b[3]); return;
	case KV_SIZE: seen = (e->data.w[2] - 16u) >> 3; return;
	case KV_MENU: edit(e->data.b[2]); break;
	case KV_KEY:
		for (i = 0; i < e->data.b[3]; ++i) {
			/* Any other key may leave the line. */
			if (typed && (e->data.w[2 + i] < 32u || e->data.w[2 + i] > 255u)) show_typed();
			key(e->data.w[2 + i]);
		}
		show_typed();
		break;
	case KV_WIDGET:
		if (e->data.b[2] != GRID) return;
		if (e->data.b[3] == KV_DOWN) move(e->data.w[3], c, 0);
		else if (e->data.b[3] == KV_DRAG) move(e->data.w[3], c, 1);
		else if (e->data.b[3] == KV_OPENED) word(e->data.w[3], c);
		else return;
		break;
	default: return;
	}
	place();
}

void editor_open(void)
{
	uint8_t i;

	if (!kv_show(EDITOR)) return;
	if (!lines[0][0])
		for (i = 0; i < sizeof sample / sizeof *sample; ++i)
			(void)strlcpy(lines[i], sample[i], COLUMNS + 1u);
	seen = 10;
	line = column = from_line = from_column = 0;
	if (!kv_create(EDITOR, 50, 30, 400, 130) && !kv_title(EDITOR, "Text editor") &&
	    !kv_menu(EDITOR, menus, sizeof menus - 1u) &&
	    !build(EDITOR, items, sizeof items / sizeof *items)) (void)kv_show(EDITOR);
	else (void)kv_close(EDITOR);
}
