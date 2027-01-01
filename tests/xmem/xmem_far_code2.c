/* CODE segment far2 in the exec zone. Calls back into segment far1 and
 * verifies that its own pages are restored before continuing. */

#include "kos.h"

/* CODE views preserve the caller mapping across nested calls. */
static unsigned char window_token(void)
{
	const volatile unsigned char *p = (const volatile unsigned char *)0x8000u;
	unsigned char sum = 0u;
	unsigned char i;

	for (i = 0u; i < 64u; ++i) {
		sum = (unsigned char)(sum + p[i]);
	}
	return sum;
}
#define WINDOW_TOKEN() window_token()

/* The primary half: a function and the far module of segment 1. */
extern int xmem_far_primary(int value);
extern unsigned int xmem_far_marker;
extern unsigned int xmem_bk_16(unsigned int a) __banked;

/* Part of the _FAR2 area: this literal is in segment 2's bank while the
 * aperture is open onto segment 2.  Byte 1 ('a' = 0x61) is the value the
 * primary half expects folded into xmem_bk2's result. */
static const char far2_text[] = "far2";

int xmem_far_entry2(int seed, int unused)
{
	unsigned char checksum = WINDOW_TOKEN();
	int value;

	/* Primary data, then primary code: two bumps per far call. */
	xmem_far_marker = xmem_far_marker + 1u;
	value = xmem_far_primary(seed);

	(void)unused;
	return (int)(((unsigned int)checksum << 8) |
		     (unsigned int)(value & 0xFF));
}

unsigned int xmem_bk2(unsigned int seed) __banked
{
	unsigned int value = xmem_bk_16(seed);
	unsigned char checksum = WINDOW_TOKEN();

	return (unsigned int)(((unsigned int)checksum << 8) |
			      ((value +
				(unsigned char)far2_text[1]) & 0xFFu));
}
