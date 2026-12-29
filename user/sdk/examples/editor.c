/** A small text editor: what a program does with a KV_GRID. The desktop
 * shows characters, colours and the cursor. Keys, the mouse and the text
 * belong to the program. */
#include "gallery.h"
#include "kos/key.h"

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

static char lines[LINES][COLUMNS + 1];
static uint8_t column, line;
static uint8_t from_column, from_line; /* the other end of the selection */
static uint8_t seen;                   /* lines of a page */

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
		show(first, last - first + 1u);
	}
	line = l;
	column = c;
	if (!keep) {
		from_line = l;
		from_column = c;
	} else show(old < l ? old : l, (old < l ? l - old : old - l) + 1u);
	(void)kv_cursor(EDITOR, GRID, 1, column, line);
}

static void type(char c)
{
	char *s = lines[line];
	uint8_t n = strlen(s);

	if (n == COLUMNS) return;
	s += column;
	n -= column;
	memmove(s + 1, s, n + 1u);
	*s = c;
	show(line, 1);
	move(line, column + 1u, 0);
}

/** Split a line, or join it with the one above. The last line gets lost. */
static void split(void)
{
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

	if (column) {
		memmove(s + column - 1, s + column, strlen(s + column) + 1u);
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
	case KV_KEY:
		for (i = 0; i < e->data.b[3]; ++i) key(e->data.w[2 + i]);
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
	    !build(EDITOR, items, sizeof items / sizeof *items)) (void)kv_show(EDITOR);
	else (void)kv_close(EDITOR);
}
