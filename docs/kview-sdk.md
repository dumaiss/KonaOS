# KView SDK: windows, widgets, menus and dialogs

For everybody who writes a program for the desktop. Begin with the [tutorial](tutorials.md#6-write-a-desktop-program), which builds a complete program. This chapter has every widget with its picture, its fields and an example. The declarations are in [desktop.h](../user/sdk/include/kos/desktop.h).

| Widget | For |
|---|---|
| [Panel](#panel) | grouping, colours, showing progress |
| [Label](#label) | text that nobody edits |
| [Button](#button) | an action |
| [Tabs](#tabs) | several pages in one window |
| [Toggle](#toggle) | on or off, or one of a few |
| [Input](#input) | one line of text |
| [Cycle](#cycle) | one of up to 20 words |
| [Scrollbar and slider](#scrollbar-and-slider) | a place or a value |
| [List](#list) | rows to choose from |
| [Grid](#grid) | text with colours and a cursor, for editors |
| [Matrix](#matrix) | equal cells, such as keys or a palette |
| [Image](#image) | pixels |

[Menus](#menus) and [dialogs](#dialogs) come after them, then [all events](#events) and [all limits](#limits).

## How it works

**The program describes, KView draws.** You hand over one block with all widgets of a window. KView keeps a copy, draws it, repaints it when windows move, and handles mouse and keys. The program learns afterwards what the user did, and changes single widgets when it wants to.

KView therefore reacts even while your program is busy. A list scrolls, a button looks pressed and a letter appears in a field. Your program only has to answer later.

```c
int main(void)
{
	struct kv_packet e;
	int rc = kv_connect(ZONE_PAGE);

	if (rc == -KOS_EHELD) return KV_RESTART; /* KView starts it again */
	if (rc) return 1;
	if (kv_create(1, 60, 40, 200, 80) || kv_title(1, "Notes") || kv_show(1)) return 2;
	while ((rc = kv_wait(0, KOS_FOREVER)) > 0)
		while (kv_event(&e) > 0)
			if (e.op == KV_CLOSE_REQUEST) return kv_close(1);
	return rc == -KOS_ESTALE ? 0 : 3; /* the desktop has gone: save and end */
}
```

The order is always the same: connect, create a hidden window, give it a title, menus and widgets, show it, then wait for events. The library needs one page as a DATA zone, `ZONES=page=4+1/data`. [Windows on the desktop](sdk.md#windows-on-the-desktop) explains the connection and its errors.

All calls return `KV_OK`, which is zero, or a positive number if KView refuses, or a negative error if the connection has failed.

### Windows

| Call | The window |
|---|---|
| `kv_create` | opens maximized. The user can restore it to the given rectangle, move it and size it |
| `kv_create_flags(..., 0)` | keeps its size. Good for a small tool |
| `kv_create_flags(..., KV_SIZABLE)` | opens with the given rectangle and can be sized |
| `kv_create_flags(..., KV_DIALOG \| KV_MODAL)` | has a thick frame, and your other windows wait. The ready [dialogs](#dialogs) do this for you |

The width is an even number. The rectangle includes the frame: a window that can be moved is 4 pixels wider and 13 higher than its contents. The desktop has 512 × 212 pixels, the bar at the top included. **A pixel is about twice as high as it is wide.**

### The block

A widget is a record of 20 bytes:

| Field | Meaning |
|---|---|
| `id` | your number, 1 to 255, once in the window. 0 for a widget that never changes and does nothing |
| `kind` | `KV_PANEL` and so on |
| `parent` | `KV_ROOT` for the window, or the index of an earlier panel in the block, beginning with 0 |
| `flags` | see below |
| `x, y, w, h` | the place inside the parent. `x` and `w` are even |
| `state, text, count, pos` | depend on the kind |

The texts follow the last record. `text` says where a text begins, counted from the first byte after the records. That byte is unused, so the first text has the number 1, and 0 means none. Texts end with a zero byte and stand in the order of their records. They use the character set CP850.

All examples below use this function to put both parts together:

```c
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
```

`PUT(buttons, button_texts)` then fills the window. KView checks everything first. If it refuses, the window stays as it was, and `kv_value` is the index of the wrong record. `KV_BAD` most often means an odd `x` or `w`, or a wrong place of a text.

If you would rather not count the places of texts, copy `build` from the [gallery example](../user/sdk/examples/gallery.c). It takes each record with its text and counts by itself.

**Variables:** a KonaOS program can have constants with values, but a variable begins as zero. Set other values when the program starts.

### Flags

| Flag | Meaning |
|---|---|
| `KV_VISIBLE` | is shown. Without it, everything inside a panel is hidden too |
| `KV_ENABLED` | can be used. Without it the text is grey |
| `KV_FOCUSED` | gets the keys at the start. At most one widget, and it needs an `id` |
| `KV_DEFAULT` | the button for Enter. At most one |
| `KV_BORDER` | a frame, for a panel, label, list, grid or image. Black lines for a matrix |
| `KV_SMALL` | letters of 4 × 6 instead of 6 × 8 pixels, for a label, button, list, grid or matrix |
| `KV_ACCENT` | red text, for a label |

The examples write `ON` for the first two:

```c
#define ON (KV_VISIBLE | KV_ENABLED)
```

### Places that follow the window

`KV_RIGHT(n)` and `KV_BOTTOM(n)` count from the far edge of the parent. As `x` or `y` a widget begins there, as `w` or `h` it ends there.

| Record | Result |
|---|---|
| `x = 8, w = KV_RIGHT(8)` | 8 pixels free on both sides, at any width |
| `x = KV_RIGHT(72), w = 64` | a button at the right edge |
| `y = KV_BOTTOM(20), h = 15` | a line of buttons at the bottom |

With these the program needs to do nothing when the user changes the size.

### Changes

| Call | Changes |
|---|---|
| `kv_update` | state, count, pos or flags. Name the fields that count: `KV_STATE \| KV_POS`. The others in the record are ignored |
| `kv_text` | the text of a label, button, input or toggle. **Only if the record has reserved room in `count`,** and at most that many characters |
| `kv_rows` | rows of a list, grid or image |
| `kv_widgets` | everything at once |

`KV_FLAGS` replaces all flags, so name also those that stay. The focus is the exception: it stays without `KV_FOCUSED`, and with it the widget gets the focus. The border and letter size of a list, grid or image cannot change.

## Panel

![Two panels, one with a frame and a title, and a gauge](images/kview/panel.png)

A rectangle that can hold other widgets, or show progress.

| Field | Use |
|---|---|
| `text` | a title in the upper line of the frame, or 0 |
| `state` | 0, colours, or `KV_GAUGE` for progress |
| `count`, `pos` | of a gauge: the whole, and the part that is done |

```c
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
```

The label has parent 0, the first record. Its place counts from the corner of that panel. Panels can lie inside panels, up to eight deep. Hide a panel to hide all it contains.

**Events:** none.

## Label

![Labels: left, centred, right, red, inverse, grey, small with a frame](images/kview/label.png)

One line of text.

| Field | Use |
|---|---|
| `text` | the text |
| `state` | `KV_CENTRE` or `KV_ALIGN_RIGHT`, and colours |
| `count` | the greatest length, if the text will change, otherwise 0 |

```c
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
```

`status` has room for 40 characters and the zero byte, as `count` says. Then `kv_text(WINDOW, STATUS, "Saved")` changes it. A text that is too long for the width is cut.

**Events:** none.

### Colours

`KV_COLOURS(text, ground)` works for labels, panels and matrices, and for each character of a grid.

| Number | Colour | |
|---:|---|---|
| 0, 1, 2, 3 | black, dark grey, light grey, white | |
| 4, 5 | red, blue | as text on a light ground |
| 6, 7 | light blue, light orange | as text on a dark ground |

A state without colours means black on white.

## Button

![Buttons: the default one, one with the focus, a disabled one and a small one](images/kview/button.png)

| Field | Use |
|---|---|
| `text` | the text |
| `count` | the greatest length, if the text will change, otherwise 0 |

A height of 15 looks right, 12 with `KV_SMALL`. The button with `KV_DEFAULT` has a thick frame.

```c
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
```

**Events:** `KV_PRESSED` when the mouse button is released over it. The user can still change their mind by leaving it first.

**Keys:** Enter and Space. Enter also presses the default button when the widget with the focus has no use for it.

## Tabs

![Two tabs, the first is active](images/kview/tabs.png)

**This is only the row of titles.** Put each page into a panel, show one and hide the others.

| Field | Use |
|---|---|
| `text` | the titles, one directly after the other |
| `count` | how many, at most 16 |
| `state` | the active one, from 0 |

The height is 13. A title takes 6 pixels for each letter and 14 more.

```c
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
```

**Events:** `KV_CHANGED`, the value is the new tab.

**Keys:** Left and Right.

## Toggle

![A check box and three radio buttons](images/kview/toggle.png)

| Field | Use |
|---|---|
| `text` | the text beside the box |
| `state` | `KV_ON` or 0, and for radio buttons the number of their group, 1 to 127 |

Toggles with the same group are radio buttons: KView switches the old one off when another goes on. Without a group each one is on or off by itself. The height is 9.

```c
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
```

**Events:** `KV_CHANGED`, the value is `KV_ON` or 0. Of a group only the button that goes on reports.

**Keys:** Space.

If the program itself chooses another radio button with `kv_update`, it must switch the old one off too.

## Input

![A field with a caret, and an OK button](images/kview/input.png)

| Field | Use |
|---|---|
| `text` | the text at the start. **There must be one, even if it is empty** |
| `count` | the greatest length, at most 255. The text needs this room and one byte more |
| `pos` | where the caret stands |
| `state` | 0, or `KV_SELECTED`: all is selected, and the first letter replaces it |

The height is 12. A longer text than the width scrolls.

```c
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
```

KView has the text while the user types. Read it with `kv_get_text` when you need it, and replace it with `kv_text`.

**Events:** `KV_CHANGED` after each change, the value is the new length. `KV_LEFT` when the field loses the focus. `KV_OPENED` for Enter, but only in a window without a default button.

**Keys:** letters, arrows, Home, End, Backspace and Delete. Ctrl+A selects all, Ctrl+C, Ctrl+X and Ctrl+V use the clipboard. The mouse selects by dragging, and its right button opens a small menu.

## Cycle

![Two cycles. The one with five words has an arrow](images/kview/cycle.png)
![The same with its menu open](images/kview/cycle-open.png)

One of several words. With up to four words a click goes to the next one. With more, a menu opens.

| Field | Use |
|---|---|
| `text` | the words, one directly after the other |
| `count` | how many, at most 20 |
| `pos` | the chosen one, from 0 |

The height is 12.

```c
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
```

**Events:** `KV_CHANGED`, the value is the new word.

**Keys:** the arrows choose the word before or after, Space does the same as a click.

## Scrollbar and slider

![A slider, a scrollbar that lies across, and an upright one](images/kview/scrollbar.png)

A slider sets a value. A scrollbar shows which part of something is visible. Lists and grids have their own scrollbar, so you need one only for an [image](#image) or for contents of your own.

| Field | Slider | Scrollbar |
|---|---|---|
| `state` | `KV_SLIDER` | 0 |
| `count` | the greatest value | the size of the whole |
| `text` | 0 | the size of the visible part |
| `pos` | the value | the first visible place |

A slider always lies across. A scrollbar lies across if it is wider than high.

```c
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
```

`text` is a number here, not the place of a text. After the window is made, `kv_update` with `KV_STATE` changes the size of the visible part.

**Events:** `KV_CHANGED`, the value is the new place. It also comes while the user drags.

**Keys:** arrows, PgUp, PgDn, Home and End. Tab stops at a slider, but not at a scrollbar.

## List

![A list with a selected row and a scrollbar](images/kview/list.png)

| Field | Use |
|---|---|
| `count` | how many rows there are, at most 65,280 |
| `state` | the selected row, or `KV_NO_ROW` |
| `pos` | the first visible row |

**KView asks for the rows it needs.** It keeps only those that can be seen, so a list of 1000 rows needs no more memory than one of ten. `KV_NEED_ROWS` tells the first row and how many. Answer with `kv_rows`. A row that has not arrived yet is grey.

```c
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
```

This works because all rows together fit into the 800 bytes of `block`. With longer rows send several smaller parts.

A row is 10 pixels high, 8 with `KV_SMALL`, and `KV_BORDER` adds two to the whole. At the right the scrollbar takes 10 pixels.

**When the rows change,** set `count` and `state` and add `KV_FORGET`. KView then asks for all visible rows again:

| What has changed | Fields for `kv_update` |
|---|---|
| rows were added at the end | `KV_COUNT` |
| rows were removed, sorted or changed | `KV_COUNT \| KV_STATE \| KV_FORGET` |
| another row is selected | `KV_STATE`. The list scrolls until it is visible |

**Events:**

| Reason | When | Value |
|---|---|---|
| `KV_CHANGED` | another row is selected | the row |
| `KV_OPENED` | double click or Enter | the row |
| `KV_RIGHT_CLICK` | the right mouse button. The row is selected already | the row, in the second value `w[3]` |

After a click with the right button KView also opens the first [menu](#menus) of the window at the pointer.

**Keys:** the arrows, PgUp, PgDn, Home, End and Enter.

## Grid

![Source text with a red number and a cursor](images/kview/grid.png)

Text with colours and a cursor, for editors. KView draws and scrolls it. **The text, the keys and the cursor belong to the program.**

| Field | Use |
|---|---|
| `count` | how many lines there are |
| `pos` | the first visible line |
| `state` | the column of the cursor, or `KV_NO_ROW` for none |
| `text` | the line of the cursor |

```c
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
```

A line is 8 pixels high. Colours 0 mean black on white.

After a change send the lines that look different with `kv_rows`, and move the cursor with `kv_cursor`. It scrolls until the cursor is visible. Send only lines that can be seen, because KView keeps no others.

**Typing at once.** `kv_line` sends the line with the cursor and the place of the cursor together. With `room` above zero KView also shows that many of the next letters itself, before your program has read them. Each still comes as `KV_KEY`, and your next `kv_line` corrects what was shown:

```c
case KV_KEY:
	for (i = 0; i < e->data.b[3]; ++i) key(e->data.w[2 + i]);
	make_row(block, line); /* the number of characters, then each with its colours */
	if (kv_line(WINDOW, TEXT, selected ? 0 : free_places, column, line, block) == KV_UNSUPPORTED) {
		/* a desktop from before this SDK: kv_rows and kv_cursor */
	}
```

`room` is how many letters the line can still take. Give zero if a letter would do something else than go in at the cursor, as with a selection. Any other key, and any other event, ends it until the next call.

**Lines that come or go.** Tell KView with one `kv_update`, and it moves the lines below as a picture:

```c
static void inserted(uint16_t line, uint16_t lines_now) /* one new line before this one */
{
	change.count = lines_now;
	change.pos = line; /* the old number of the first line that only moves */
	(void)kv_update(WINDOW, TEXT, KV_COUNT | KV_MOVE, &change);
	send_lines(line, 1);
}
```

`pos` is the old number of the first line behind the change, and the new `count` says how far the lines move. Send only the lines that are new or look different. KV_MOVE goes with `KV_COUNT`, not with `KV_POS` or `KV_FORGET`.

**Events:** all have the column as value `w[2]` and the line as second value `w[3]`.

| Reason | When |
|---|---|
| `KV_DOWN`, `KV_DRAG`, `KV_UP` | the left mouse button is pressed, moved while held, released |
| `KV_OPENED` | double click |
| `KV_RIGHT_CLICK` | the right mouse button. No menu opens here |

**Keys:** every key comes as `KV_KEY`, up to four at once. Change the text for all of them, then send the lines once. Shortcuts of your menus arrive as `KV_MENU`.

The [editor example](../user/sdk/examples/editor.c) has everything: typing, selecting, copying and pasting.

## Matrix

![Sixteen keys of a calculator, one selected](images/kview/matrix.png)

| Field | Use |
|---|---|
| `text` | the texts, line by line, one directly after the other. Empty ones are allowed |
| `count` | `KV_CELLS(columns, rows)`, together at most 256 cells |
| `pos` | the selected cell, counted line by line from 0, or `KV_NO_ROW` |
| `state` | colours |

All cells have the same size. For lines at the right and lower edge make `w` a multiple of the columns and 2 more, and `h` a multiple of the rows and 1 more.

```c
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
```

**Events:** `KV_CHANGED` when another cell is selected, and `KV_PRESSED` for a click, Enter or Space. The value is the cell. A click on a new cell brings both.

**Keys:** arrows, Enter and Space.

## Image

![Two pictures, one in greys and one with stripes of all colours](images/kview/image.png)

| Field | Use |
|---|---|
| `count` | how many rows of pixels there are |
| `pos` | the first visible row |
| `state` | 0 for the four greys, or `KV_DEEP` for the colours 0 to 14 |

KView asks for rows as it does for a list. A row is its number of bytes, at most 254, then the pixels from the left:

| | Pixels in a byte | 100 pixels need |
|---|---|---:|
| four greys | four, the left one in the highest bits | 25 bytes |
| `KV_DEEP` | two, the left one in the higher half | 50 bytes |

```c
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
```

A border takes 4 pixels of the width and 2 of the height. An image has no scrollbar of its own. Put a [scrollbar](#scrollbar-and-slider) beside it, and when that reports `KV_CHANGED`, set the image's `pos` with `kv_update`. The [gallery](../user/sdk/examples/controls.c) does this.

**An image needs memory:** all visible rows of a window together must fit into 6,528 bytes. 160 × 100 pixels in four greys take 4,100, with `KV_DEEP` they would take 8,100, which is too much.

**Events:** only `KV_NEED_ROWS`.

## Menus

![An open menu with two commands, a line and shortcuts](images/kview/menu.png)

The menus of the front window stand in the bar, between the cup and the Window menu. All of them together are one constant string:

```c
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
```

`kv_menu(WINDOW, menus, sizeof menus - 1u)` sets them.

| Part | Meaning |
|---|---|
| `"\2"` | the number of menus |
| `"File\0" "\3"` | a title, and the number of its lines. `KV_LINE` counts too |
| `KV_ITEM(command, flags, key, text)` | one line. `"\1\0"` is the command 1, low byte first |
| flags | `"\0"`, or `"\1"` for grey, or `"\2"` for a mark |
| `KV_CTRL("\17")` | the shortcut Ctrl+O. **The numbers are octal:** A is 1, H is 10, O is 17, Z is 32 |
| `KV_LINE` | a separating line |

`kv_item` changes the flags of one line. `KV_MENU` brings the command as `w[1]`, no matter whether the user took the mouse or the shortcut.

**The first menu also opens at the pointer** when the user presses the right mouse button in the window. Put there what can be done with a selected row.

## Dialogs

Each of these calls opens a window, waits for the answer and closes it. Your program links only those that it uses. A negative result means that the dialog could not open, or that the desktop has gone.

### Alert

![A question with three buttons](images/kview/alert.png)

Up to four lines of 40 characters and one to three buttons. A zero leaves a button out.

```c
static uint8_t may_close(void)
{
	switch (kv_alert("KEdit", "Save changes to MAIN.MOD\nbefore closing?",
			 "Yes", "No", "Cancel")) {
	case KV_ACCEPT: return save();
	case KV_DECLINE: return 1;
	}
	return 0; /* Cancel, or an error */
}
```

### Prompt

![A field with a title](images/kview/prompt.png)

One line of text, at most 200 characters. The variable has the proposal, and changes only if the user accepts.

```c
static void ask_name(void)
{
	static char user[21]; /* the proposal, and then the answer */

	if (kv_prompt("New player", "Your name", user, sizeof user - 1u) == KV_ACCEPT)
		(void)kv_text(WINDOW, STATUS, user);
}
```

### Choice

![A list with OK and Cancel](images/kview/choice.png)

One of up to 255 rows. The result is the row, or `KV_NO_CHOICE`.

```c
static void ask_page(void)
{
	static const char *const pages[] = {"CP437  US", "CP850  Latin-1", "CP866  Cyrillic"};
	static uint8_t used;
	int rc = kv_choice("Code page", pages, 3, used);

	if (rc >= 0 && rc != KV_NO_CHOICE) used = rc;
}
```

### File

![A folder with files, a field for the name, Cancel and Open](images/kview/file.png)

| Mode | The user chooses |
|---|---|
| `KV_FILE_OPEN` | a file that exists |
| `KV_FILE_SAVE` | a name. If the file exists, the dialog asks before it is replaced |
| `KV_FILE_FOLDER` | a folder |

The filter is a list of endings, or zero for all files. You lend memory for the names: 2 KB are enough for about 140.

```c
static char path[KOS_PATH_MAX]; /* the last file is the next proposal */

static void ask_file(void)
{
	static char names[2048]; /* only for the time of the call */

	if (kv_file(KV_FILE_OPEN, "MOD DEF", path, names, sizeof names) == KV_ACCEPT)
		load(path); /* it is complete, for example /fs/SRC/MAIN.MOD */
}
```

### Progress

![A gauge with a line of text and Cancel](images/kview/progress.png)

For work of more than a second or two. Call `kv_progress` often, because it also notices Cancel.

```c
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
```

### The hourglass

`kv_busy(WINDOW, 1)` makes the pointer an hourglass, and `kv_busy(WINDOW, 0)` an arrow again. Use it for work of about two seconds that leaves events waiting. It ends by itself after ten seconds. A rule that works well: below half a second nothing, up to two or three seconds the hourglass, and for longer work a text in the window that says what happens, or a progress dialog.

### Your other windows meanwhile

A dialog waits, but the windows behind it may still need rows. Set `kv_others` once to a function that handles events, usually the same one as in the main loop. It must not open another dialog.

## Events

`kv_event` fills a `struct kv_packet`. `op` says what has happened. `w[0]` is always the window.

| `op` | Data | Meaning |
|---|---|---|
| `KV_WIDGET` | id `b[2]`, reason `b[3]`, value `w[2]`, second value `w[3]` | the user has used a widget |
| `KV_NEED_ROWS` | id `b[2]`, how many `b[3]`, first `w[2]` | a list, grid or image needs rows |
| `KV_MENU` | command `w[1]` | a line of a menu |
| `KV_KEY` | id `b[2]`, how many `b[3]`, keys from `w[2]` | keys that KView has no use for, and all keys of a grid |
| `KV_CLOSE_REQUEST` | | the user wants to close the window. `kv_close` accepts. Do nothing, and it stays |
| `KV_SIZE` | width `w[1]`, height `w[2]`, mode `b[6]` | the size inside the frame, after the window is shown and after each change |
| `KV_FOCUS` | `b[2]`: 1 in front, 0 not | |
| `KV_MOVED` | x `w[1]`, y `w[2]` | |
| `KV_INPUT_LOST` | | too many events were waiting, and some are gone |

The keys without a use are for instance letters in a window with only buttons. Their numbers are in [key.h](../user/sdk/include/kos/key.h).

**A busy program gets no backlog.** Place, size and focus come only with their latest state, and quick changes of the same widget are put together. After `KV_INPUT_LOST` presses are missing. Read fields again with `kv_get_text`, if you keep a copy of them.

### Keys that KView handles itself

Tab goes to the next widget in the order of the records. F10 opens the menus, F6 goes to the next window, Ctrl+W asks to close, Ctrl+R maximizes and restores.

## Limits

| | |
|---|---:|
| windows of a program, not counting a dialog | 4 |
| windows of all programs | 8 |
| programs with a connection | 6 |
| widgets in a window | 40 |
| bytes for the records and texts of a window | 800 |
| lists, grids and images in a window | 8 |
| bytes for their visible rows | 6,528 |
| bytes in one `kv_rows` | 800 |
| characters in a row of a list, and of a grid | 128 and 127 |
| characters of a title | 63 |
| menus of a window | 6 |
| lines of a menu | 16 |
| characters of a menu title and of a line | 16 and 32 |
| bytes for all menus of a window | 800 |

A window that can be sized must fit with its largest size, also if it opens small. `KV_NO_ROOM` tells that something of this, or the memory of the machine, is used up.

## What refusals mean

| Result | Usual reason |
|---|---|
| `KV_BAD` | an odd `x` or width, a wrong place or length of a text, an `id` twice, a text longer than its `count` |
| `KV_UNKNOWN` | no window with this number |
| `KV_DUPLICATE` | the number of a window is in use |
| `KV_NO_ROOM` | a limit is reached |
| `KV_UNSUPPORTED` | this KView does not know the widget |
| `-KOS_ESTALE` | the desktop has ended. Save without asking, and end |

## See also

- [Gallery](../user/sdk/examples/gallery.c), [more widgets](../user/sdk/examples/controls.c) and [editor](../user/sdk/examples/editor.c): one program with all of this
- [Notes](../user/sdk/examples/notes.c): two windows in one short file
- [Application packages](app-sdk.md): an APP with a name and icons
- [How fast the desktop reacts](measurements.md#what-a-user-notices)
