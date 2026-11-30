/* KonaOS far-data SDK demo: the primary half.
 *
 * The smallest complete far-data program: `levels.c` is compiled through
 * the exe_program `DATA1=` option (its `const` table in the area
 * `_DATA1`, its zeroed array in `_DATA1B`, the pair linked at 8000h as
 * one mappable DATA segment) and `fardata_far.c` through `FAR1=` (a
 * `__banked` entry, the container's first row).
 *
 * The program maps its own segment and uses the sources' symbols as plain
 * pointers while the window is open, writes the zeroed half, copies two
 * values out of the table, restores the caller's mapping, and only then
 * makes the banked call - one far window serves far code or far data,
 * never both (architecture 7.2).
 *
 * Built with the Zephyr-80 Mk2 SDK `levels.c` is the bound DATA segment
 * `levels` of the data zone `lv` (4000h, DATASEGS=levels@lv) and
 * `fardata_far.c` the CODE segment `far` of the CODE zone `exec` (8000h):
 * the program shows its segment's object in its zone with a view (the
 * symbols are then plain pointers) and, the zones being independent,
 * makes the banked call with the view still open.
 */

#include "kos.h"
#if defined(KOS_BOARD_MK2)
#include "zones.h"
#endif

#define SEGMENT 1u

/* The window's first byte: the program's own memory while the window is
 * closed, the table while segment 1 is mapped. */
#define WINDOW_BYTE (*(volatile const unsigned char *)0x8000u)

/* The DATA1 sources' symbols: 8000h and up, visible while segment 1 is
 * mapped. */
extern const unsigned char levels[];
extern unsigned char history[];

/* The FAR1 entry (fardata_far.c): `__banked`, so a plain C call goes
 * through the SDK trampoline. */
extern int fardata_far_sum(int a, int b) __banked;

#if defined(KOS_BOARD_MK2)
int main(void)
{
	struct kos_seg_info info;
	struct kview v;
	unsigned int i;

	console_puts("fardata: begin\r\n");
	if (seginfo(SEG_LEVELS, &info) != 0 || info.kind != KOS_SEG_KIND_DATA ||
	    info.zone != ZONE_LV ||
	    xview(info.handle, 0ul, info.size, ZONE_LV, &v) != 0 ||
	    vopen(&v) != 0) {
		console_puts("fardata: FAIL view\r\n");
		return 1;
	}
	printf("fardata: window %04x\r\n", (unsigned int)v.ptr);

	/* The 4 KiB table, read through the open view. */
	if (levels[0] != 0x10u || levels[3u * 512u] != 0x40u ||
	    levels[7u * 512u] != 0x80u) {
		console_puts("fardata: FAIL table\r\n");
		return 1;
	}

	/* The 2 KiB zeroed half: zeroes before the first write, then ours. */
	if (history[0] != 0u || history[2047] != 0u) {
		console_puts("fardata: FAIL zeroes\r\n");
		return 1;
	}
	for (i = 0u; i < 2048u; ++i) {
		history[i] = (unsigned char)i;
	}
	if (history[0] != 0u || history[1000] != (unsigned char)1000u ||
	    history[2047] != (unsigned char)2047u) {
		console_puts("fardata: FAIL write\r\n");
		return 1;
	}
	console_puts("fardata: table and history OK\r\n");

	/* The banked call runs in the CODE zone while the view stays open
	 * in the data zone. */
	printf("fardata: far sum %04x\r\n",
	       (unsigned int)fardata_far_sum(levels[0], levels[512]));
	if (vclose(&v) != 0) {
		console_puts("fardata: FAIL close\r\n");
		return 1;
	}
	console_puts("fardata: done\r\n");
	return 0;
}
#else
int main(void)
{
	unsigned char before;
	unsigned char saved = 0u;
	void *window;
	unsigned int i;

	console_puts("fardata: begin\r\n");

	before = WINDOW_BYTE;
	window = farmap(SEGMENT, &saved);
	if (window != (void *)0x8000u) {
		printf("fardata: FAIL map %d\r\n", (int)saved);
		return 1;
	}
	printf("fardata: window %04x\r\n", (unsigned int)window);

	/* The 4 KiB table, read through the open window. */
	if (levels[0] != 0x10u || levels[3u * 512u] != 0x40u ||
	    levels[7u * 512u] != 0x80u) {
		console_puts("fardata: FAIL table\r\n");
		return 1;
	}

	/* The 2 KiB zeroed half: zeroes before the first write, then ours. */
	if (history[0] != 0u || history[2047] != 0u) {
		console_puts("fardata: FAIL zeroes\r\n");
		return 1;
	}
	for (i = 0u; i < 2048u; ++i) {
		history[i] = (unsigned char)i;
	}
	if (history[0] != 0u || history[1000] != (unsigned char)1000u ||
	    history[2047] != (unsigned char)2047u) {
		console_puts("fardata: FAIL write\r\n");
		return 1;
	}
	console_puts("fardata: table and history OK\r\n");

	/* Two values copied out of the table, the mapping handed back, then
	 * the banked call: the far half reads no pointer into the window. */
	{
		int a = levels[0];
		int b = levels[512];

		farunmap(saved);
		if (WINDOW_BYTE != before) {
			console_puts("fardata: FAIL unmap\r\n");
			return 1;
		}
		printf("fardata: far sum %04x\r\n",
		       (unsigned int)fardata_far_sum(a, b));
	}

	console_puts("fardata: done\r\n");
	return 0;
}
#endif
