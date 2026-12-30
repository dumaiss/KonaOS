/* KonaOS SDK example: menus.
 *
 * Built by the examples Makefile with `LIBS=tui`. The same program shows its
 * menus in the bar of the desktop, on the console and over a serial line.
 * F10 opens them, and the mouse where there is one.
 */

#include "kos.h"
#include "kos/process.h"
#include "tui.h"

enum { ADD = 1, CLEAR, WORK, LEAVE };

static const struct tui_bar_item count_items[] = {
	{"Add One", 'A' - '@', ADD},
	{"Clear", TUI_KEY_NONE, CLEAR},
	{0},
	{"Work", TUI_KEY_NONE, WORK}
};
static const struct tui_bar_item program_items[] = {
	{"Exit", 'Q' - '@', LEAVE}
};
static const struct tui_bar_menu menus[] = {
	{"Count", count_items, sizeof count_items / sizeof *count_items},
	{"Program", program_items, 1u}
};

/* What the longest pull-down covers. */
static struct tui_cell saved[16u * 6u];
static const struct tui_bar bar = {
	"Menus", LEAVE, menus, 2u, saved, sizeof saved
};

int main(void)
{
	unsigned int count = 0u;
	uint16_t id = 0u;
	int result = tui_init();

	if (result >= 0) result = tui_bar_open(&bar);
	if (result < 0) {
		tui_shutdown();
		printf("TUI MENU FAIL %d\r\n", result);
		return 1;
	}
	/* The keys do all if there is no mouse. */
	(void)tui_mouse_enable(0u);
	(void)tui_puts_xy(0u, 2u, "F10 opens the menus.");
	do {
		tui_key_t key;

		tui_begin();
		(void)tui_gotoxy(0u, 4u);
		(void)tui_printf("Count: %u   ", count);
		(void)tui_end();
		/* Gray while there is nothing to clear. */
		tui_bar_gray(CLEAR, count == 0u);
		tui_bar_update();
		key = tui_getkey();
		id = tui_bar_key(key);
		if (key == 'A' - '@') id = ADD;
		if (key == 'Q' - '@') id = LEAVE;
		if (id == ADD) ++count;
		if (id == CLEAR) count = 0u;
		/* Ten seconds without a look at the keys. If something else is
		 * chosen meanwhile, the desktop offers to stop the program. */
		if (id == WORK) (void)kos_wait_any(0u, 0u, 1600u, 0u);
	} while (id != LEAVE);
	tui_shutdown();
	printf("TUI MENU PASS count=%u\r\n", count);
	return 0;
}
