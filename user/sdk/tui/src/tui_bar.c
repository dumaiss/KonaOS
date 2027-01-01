/** The menus of a program: drawn here in row 0, or by the desktop. */
#include "tui_internal.h"
#include "kos.h"
#include "kos/below.h"
#include "kos/console.h"
#include "klibc/string.h"

#define NONE 0xffu
#define FRAME 2u        /* its two columns or rows */
#define LEAVE 0xffffu   /* results of pull_down beside IDs */
#define LEFT 0xfffeu
#define RIGHT 0xfffdu

static const struct tui_bar *bar;
static uint8_t changed;
#define MENUS 5u
static uint16_t grays[MENUS];  /* a bit for each item */

/* --- the desktop shows them ---------------------------------------------- */

static uint16_t page, at;

static void put(const uint8_t *bytes, uint8_t length)
{
	(void)xwrite(page, at, bytes, length);
	at += length;
}

/** Up to nine bytes and a text with its zero. */
static void put_line(uint8_t n, const char *text)
{
	uint8_t length = (uint8_t)(strlen(text) + 1u);

	if (length > TUI_RUN_MAX - 9u) return;
	memcpy(tui_run + n, text, length);
	put(tui_run, (uint8_t)(n + length));
}

static uint8_t head(uint16_t id, uint8_t gray, tui_key_t key)
{
	tui_run[0] = (uint8_t)id;
	tui_run[1] = (uint8_t)(id >> 8);
	tui_run[2] = gray != 0u;
	tui_run[3] = (uint8_t)key;
	tui_run[4] = (uint8_t)(key >> 8);
	return 5u;
}

/** Write the block, then its length. The run buffer is free between flushes. */
static int send(uint8_t news)
{
	const struct tui_bar_menu *menu = bar->menus;
	const struct tui_bar_item *item;
	uint8_t m, i;
	uint16_t gray;
	int rc = xopen(KOS_SCREEN_PAGE);

	if (rc < 0) return rc;
	page = (uint16_t)rc;
	at = KOS_SCREEN_MENUS + 2u;
	tui_run[0] = (uint8_t)(bar->count + 1u);
	put_line(1u, bar->name);
	tui_run[0] = 1u;
	put(tui_run, 1u);
	put_line(head(bar->quit, 0u, TUI_KEY_NONE), "Quit");
	for (m = bar->count; m != 0u; --m, ++menu) {
		put_line(0u, menu->title);
		put(&menu->count, 1u);
		gray = grays[bar->count - m];
		for (i = menu->count, item = menu->items; i != 0u;
		     --i, ++item, gray >>= 1) {
			if (item->text == (const char *)0) {
				(void)head(0u, 0u, TUI_KEY_NONE);
				put(tui_run, 2u);
			} else put_line(head(item->id, (uint8_t)gray & 1u, item->key),
					item->text);
		}
	}
	at -= KOS_SCREEN_MENUS + 2u;
	(void)xwrite(page, KOS_SCREEN_MENUS, &at, 2u);
	(void)xfree(page);
	con_app((uint8_t)(KOS_SCREEN->app | KOS_APP_MENUS), news);
	return 0;
}

/* --- drawn here ------------------------------------------------------------ */

static void title_text(uint8_t x, uint8_t y, const char *text, tui_style_t style)
{
	(void)tui_set_style(style);
	(void)tui_puts_xy(x, y, text);
}

/** Column of a title. They have a blank between them. */
static uint8_t column(uint8_t m)
{
	uint8_t x = 0u, i;

	for (i = 0u; i < m; ++i) x += (uint8_t)(strlen(bar->menus[i].title) + 1u);
	return x;
}

static uint8_t title_at(uint8_t x)
{
	uint8_t m;

	for (m = 0u; m < bar->count; ++m)
		if (x >= column(m) && x < (uint8_t)(column((uint8_t)(m + 1u)) - 1u))
			return m;
	return NONE;
}

/** Reverse, with the chosen title in normal video. */
static void draw_titles(uint8_t chosen)
{
	struct tui_rect row;
	uint8_t m;

	row.x = row.y = 0u;
	row.w = tui_state.screen.cols;
	row.h = 1u;
	(void)tui_fill(&row, ' ', TUI_STYLE_STATUS);
	for (m = 0u; m < bar->count; ++m)
		title_text(column(m), 0u, bar->menus[m].title,
			   m == chosen ? TUI_STYLE_NORMAL : TUI_STYLE_STATUS);
	(void)tui_set_style(TUI_STYLE_NORMAL);
}

/** "F10" or "^S". Return its length. */
static uint8_t key_name(tui_key_t key, char *to)
{
	uint8_t n = 2u;

	to[0] = '^';
	to[1] = (char)(key + 64u);
	if (key >= TUI_KEY_F1 && key <= TUI_KEY_F12) {
		key -= TUI_KEY_F1 - 1u;
		to[0] = 'F';
		if (key > 9u) {
			to[1] = '1';
			to[2] = (char)(key + 38u);
			n = 3u;
		} else to[1] = (char)(key + 48u);
	} else if (key == TUI_KEY_NONE || key > 26u) n = 0u;
	to[n] = '\0';
	return n;
}

static struct tui_rect box;
static uint8_t open_menu;

static uint8_t is_gray(uint8_t i)
{
	return (uint8_t)(grays[open_menu] >> i) & 1u;
}

/** The console has only normal and reverse, so an item that is gray shows its
 * blanks as middle dots. */
static void draw_item(const struct tui_bar_item *item, uint8_t row, uint8_t chosen)
{
	char line[36], name[4];
	uint8_t width = (uint8_t)(box.w - FRAME), i;
	uint8_t key = (uint8_t)(width - key_name(item->key, name));

	if (item->text == (const char *)0) {
		(void)tui_hline((uint8_t)(box.x + 1u), (uint8_t)(box.y + 1u + row),
				width, TUI_FRAME_SINGLE);
		return;
	}
	memset(line, ' ', width);
	memcpy(line, item->text, strlen(item->text));
	(void)strlcpy(line + key, name, 4u);
	line[width] = '\0';
	if (is_gray(row) != 0u)
		for (i = 0u; i < width; ++i)
			if (line[i] == ' ') line[i] = (char)0xFA;
	title_text((uint8_t)(box.x + 1u), (uint8_t)(box.y + 1u + row), line,
		   chosen != 0u ? TUI_STYLE_SELECTED : TUI_STYLE_NORMAL);
}

/** Only a left press or the wheel counts, the wheel as an arrow. */
static tui_key_t next(struct tui_mouse *ev)
{
	for (;;) {
		tui_key_t key = tui_getkey();

		if (key != TUI_KEY_MOUSE) return key;
		if (tui_mouse_hook->get(ev) < 0) continue;
		if (ev->kind == TUI_MOUSE_WHEEL)
			return ev->wheel > 0 ? TUI_KEY_UP : TUI_KEY_DOWN;
		if ((ev->pressed & TUI_MOUSE_LEFT) != 0u) return key;
	}
}

/** Return an ID, zero for Escape, or LEAVE, LEFT or RIGHT. */
static uint16_t pull_down(uint8_t m)
{
	const struct tui_bar_menu *menu = bar->menus + m;
	const struct tui_bar_item *item = menu->items;
	uint8_t i, n, row = 0u, old;
	uint16_t result = 0u;
	char name[4];

	open_menu = m;
	box.x = column(m);
	box.y = 1u;
	box.w = 0u;
	box.h = (uint8_t)(menu->count + FRAME);
	for (i = menu->count; i != 0u; --i, ++item) {
		if (item->text == (const char *)0) continue;
		n = key_name(item->key, name);
		if (n != 0u) n += 2u;
		n += (uint8_t)strlen(item->text);
		if (n > 35u) n = 35u;
		if (n > box.w) box.w = n;
	}
	box.w += FRAME;
	if (box.x + box.w > tui_state.screen.cols)
		box.x = (uint8_t)(tui_state.screen.cols - box.w);
	if (tui_save(&box, bar->saved, bar->saved_size) < 0) return LEAVE;
	item = menu->items;
	tui_begin();
	(void)tui_fill(&box, ' ', TUI_STYLE_NORMAL);
	(void)tui_frame(&box, TUI_FRAME_SINGLE, TUI_STYLE_NORMAL);
	for (i = 0u; i < menu->count; ++i) draw_item(item + i, i, i == 0u);
	(void)tui_end();
	for (;;) {
		struct tui_mouse ev;
		tui_key_t key = next(&ev);

		if (key == TUI_KEY_MOUSE) {
			if ((uint8_t)(ev.col - box.x) >= box.w ||
			    (uint8_t)(ev.row - box.y) >= box.h) {
				result = LEAVE;
				break;
			}
			/* A click on an item is Enter there. */
			i = (uint8_t)(ev.row - box.y - 1u);
			if (i >= menu->count) continue;
			if (item[i].text == (const char *)0 || is_gray(i) != 0u)
				continue;
			result = item[i].id;
			break;
		}
		if (key == TUI_KEY_ESC) break;
		if (key == TUI_KEY_F10) { result = LEAVE; break; }
		if (key == TUI_KEY_LEFT) { result = LEFT; break; }
		if (key == TUI_KEY_RIGHT) { result = RIGHT; break; }
		if (key == 13u || key == 10u) {
			if (is_gray(row) != 0u) continue;
			result = item[row].id;
			break;
		}
		if (key != TUI_KEY_UP && key != TUI_KEY_DOWN) continue;
		old = row;
		do {
			if (key == TUI_KEY_UP) row = row == 0u ? (uint8_t)(menu->count - 1u) :
							  (uint8_t)(row - 1u);
			else if (++row == menu->count) row = 0u;
		} while (item[row].text == (const char *)0);
		tui_begin();
		draw_item(item + old, old, 0u);
		draw_item(item + row, row, 1u);
		(void)tui_end();
	}
	(void)tui_set_style(TUI_STYLE_NORMAL);
	(void)tui_restore(&box, bar->saved, bar->saved_size);
	return result;
}

/** From title m, with its menu open or not. */
static uint16_t browse(uint8_t m, uint8_t open)
{
	uint8_t visible = tui_state.cursor_visible;
	uint16_t id = 0u;

	for (;;) {
		struct tui_mouse ev;
		tui_key_t key = TUI_KEY_DOWN;

		tui_begin();
		draw_titles(m);
		(void)tui_cursor_hide();
		(void)tui_end();
		if (open == 0u) key = next(&ev);
		open = 0u;
		if (key == TUI_KEY_MOUSE) {
			if (ev.row != 0u || title_at(ev.col) == NONE) break;
			m = title_at(ev.col);
			key = TUI_KEY_DOWN;
		}
		if (key == TUI_KEY_ESC || key == TUI_KEY_F10) break;
		if (key == TUI_KEY_DOWN || key == 13u || key == 10u) {
			id = pull_down(m);
			if (id != 0u && id < RIGHT) break;
			if (id == LEAVE) { id = 0u; break; }
			if (id == 0u) continue;
			key = id == LEFT ? TUI_KEY_LEFT : TUI_KEY_RIGHT;
			open = 0u;
			id = 0u;
		}
		if (key == TUI_KEY_LEFT) m = m == 0u ? (uint8_t)(bar->count - 1u) :
						 (uint8_t)(m - 1u);
		else if (key == TUI_KEY_RIGHT && ++m == bar->count) m = 0u;
	}
	tui_begin();
	draw_titles(NONE);
	tui_state.cursor_visible = visible;
	(void)tui_end();
	return id;
}

/* --- both ------------------------------------------------------------------- */

int tui_bar_open(const struct tui_bar *with)
{
	int rc;

	if (tui_state.initialized == 0u || with == (const struct tui_bar *)0 ||
	    with->count > MENUS)
		return -KOS_EINVAL;
	bar = with;
	changed = 0u;
	memset(grays, 0, sizeof grays);
	if (con_below) {
		rc = send(2u);
		if (rc < 0) return rc;
		if (tui_state.below == 0u && tui_state.screen.rows < TUI_MAX_ROWS) {
			tui_state.below = 1u;
			++tui_state.screen.rows;
			++tui_state.window.h;
		}
		return 0;
	}
	draw_titles(NONE);
	return 0;
}

uint16_t tui_bar_key(tui_key_t key)
{
	struct tui_mouse ev;
	uint8_t m;

	if (key == TUI_KEY_BAR) return tui_state.chosen;
	if (con_below) {
		if (key == TUI_KEY_F10) console_menu();
		return 0u;
	}
	/* Ctrl+O, because the serial receiver can lose a part of F10. */
	if (key == TUI_KEY_F10 || key == 15) return browse(0u, 0u);
	if (key == TUI_KEY_MOUSE && tui_mouse_hook->get(&ev) >= 0 &&
	    (ev.pressed & TUI_MOUSE_LEFT) != 0u && ev.row == 0u) {
		m = title_at(ev.col);
		if (m != NONE) return browse(m, 1u);
	}
	return 0u;
}

void tui_bar_gray(uint16_t id, uint8_t gray)
{
	const struct tui_bar_menu *menu = bar->menus;
	const struct tui_bar_item *item;
	uint16_t bit;
	uint8_t m, i;

	for (m = 0u; m < bar->count; ++m, ++menu) {
		bit = 1u;
		for (i = menu->count, item = menu->items; i != 0u;
		     --i, ++item, bit <<= 1) {
			if (item->text == (const char *)0 || item->id != id ||
			    ((grays[m] & bit) != 0u) == (gray != 0u)) continue;
			grays[m] ^= bit;
			changed = 1u;
		}
	}
}

void tui_bar_update(void)
{
	if (changed == 0u) return;
	changed = 0u;
	if (con_below) (void)send(1u);
}

void tui_bar_pause(uint8_t on)
{
	if (!con_below) return;
	KOS_SCREEN->app = on != 0u ? KOS_SCREEN->app | KOS_APP_PAUSED :
				     KOS_SCREEN->app & (uint8_t)~KOS_APP_PAUSED;
}
