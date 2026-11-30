/* KonaOS far-code SDK demo: the primary half.
 *
 * The simplest complete far-code program: `fardemo_far.c` is compiled
 * into the `_FAR1` area and linked at 8000h through the exe_program
 * FAR1= option, so it is segment 1, the packer proves the 7.2 link rule
 * (this image, its BSS and the whole stack stay outside 8000h-BFFFh), and
 * the far entry is called as plain C: it is `__banked`, so SDCC emits the
 * banked call and the SDK's trampoline maps the segment and restores the
 * previous mapping.
 *
 * The far code prints its own line from a far-area buffer (a console
 * syscall whose buffer is the aperture) and calls back into primary code
 * (`fardemo_add`); it returns the token in force while it runs, so this
 * half proves which mapping ran the code.
 *
 * Built with the Zephyr-80 Mk2 SDK the far half is the CODE segment `far`
 * of the CODE zone `exec` at 8000h (ZONES=exec=4+2/code OVERLAYS=far@exec
 * PLACE=fardemo_far.c=far): the call activates the view the loader
 * prepared for it, and the "token" is the zone's first byte - the
 * segment's first code byte while it runs (its object holds the same
 * byte), the program's own page, zeroed here, otherwise.
 */

#include "kos.h"

#define SEGMENT 1u
#define SEED    0x2Au

/* Primary code the far entry calls directly (address < 8000h). */
int fardemo_add(int value);

int fardemo_add(int value)
{
	return value + 1;
}

/* The far entry (fardemo_far.c, linked at 8000h as segment 1):
 * `__banked`, so a plain C call goes through the SDK trampoline, which
 * maps the segment the definition declared (FAR1=, id 1). */
extern int fardemo_far_main(int seed, int token) __banked;

int main(void)
{
	int token;
	int result;
	unsigned int expected;

	console_puts("fardemo: begin\r\n");

#if defined(KOS_BOARD_MK2)
	/* The segment's object holds its code: its first byte is what the
	 * zone shows while the far half runs. */
	{
		struct kos_seg_info info;
		unsigned char first = 0u;

		if (seginfo(SEGMENT, &info) != 0 ||
		    info.kind != KOS_SEG_KIND_CODE ||
		    xread(info.handle, 0ul, &first, 1u) != 1) {
			console_puts("fardemo: FAIL segment\r\n");
			return 1;
		}
		*(volatile unsigned char *)0x8000u = 0u;
		token = first;
		printf("fardemo: view %02x\r\n", (unsigned int)info.view);
	}
#else
	/* The aperture token of this program's own FAR_CODE segment. */
	token = segmap(SEGMENT);
	if (token < 1) {
		printf("fardemo: FAIL map %d\r\n", (unsigned int)token);
		return 1;
	}
#endif
	printf("fardemo: token %02x\r\n", (unsigned int)token);

	/* The banked call: a plain C call, mapped by the trampoline from
	 * the id the definition declared.  The far entry prints its line,
	 * calls primary code and returns (token in force << 8) |
	 * (seed + 1). */
	result = fardemo_far_main(SEED, token);
	expected = ((unsigned int)token << 8) | (unsigned int)(SEED + 1);
	if ((unsigned int)result != expected) {
		printf("fardemo: FAIL call %04x\r\n",
			   (unsigned int)result);
		return 1;
	}
	printf("fardemo: far result %04x\r\n", (unsigned int)result);

	/* The trampoline restored the mapping: the aperture is closed
	 * again (Mk2: the zone shows the program's own page). */
#if defined(KOS_BOARD_MK2)
	if (*(volatile unsigned char *)0x8000u != 0u) {
		console_puts("fardemo: FAIL restore\r\n");
		return 1;
	}
#endif
	console_puts("fardemo: PASS\r\n");
	return 0;
}
