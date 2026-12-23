/* CODE segment far1 in the exec zone. Exercises permanent callbacks,
 * syscall buffers, nested execution and SDCC banked-call arguments. */

#include "kos.h"
#include "../foreground.h"

#define CHILD_PATH "/system/xmem_child.exe"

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

/* The primary half: a function and a static, both outside the aperture. */
extern int xmem_far_primary(int value);
extern unsigned int xmem_far_marker;

/* CODE views preserve the caller mapping across nested calls. */
static const char far_text[] = "xmem-far: far code says hello\r\n";

int xmem_far_entry(int handle, int arg)
{
	unsigned char checksum = WINDOW_TOKEN();
	unsigned int text = (unsigned int)(sizeof(far_text) - 1u);
	int status;

	/* Data outside the aperture: the primary static. */
	xmem_far_marker = xmem_far_marker + 1u;

	/* Primary code, called directly from the far bank. */
	if (xmem_far_primary(arg) != arg + 1) {
		return -1;
	}
	/* A driver call whose buffer is the far bank. */
	if (console_write(far_text, text) != (int)text) {
		return -1;
	}
	/* A syscall whose buffer is the far bank. */
	if (xwrite((unsigned int)handle, 0u, far_text, text) !=
	    (int)text) {
		return -1;
	}
	/* CODE views preserve the caller mapping across nested calls. */
	status = foreground(CHILD_PATH, (const char *)arg);
	return (int)(((unsigned int)checksum << 8) |
		     (unsigned int)(status & 0xFF));
}

int xmem_far_exit(int status, int unused)
{
	(void)unused;
	exit((unsigned int)status); /* does not return */
	return -1;
}

/* CODE views preserve the caller mapping across nested calls. */

unsigned char xmem_bk_c(void) __banked
{
	return 0xC5u;
}

unsigned int xmem_bk_c16(void) __banked
{
	return 0x1234u;
}

unsigned long xmem_bk_c32(void) __banked
{
	return 0x12345678ul;
}

unsigned char xmem_bk_8(unsigned char a) __banked
{
	return (unsigned char)(a + 1u);
}

unsigned char xmem_bk_88(unsigned char a, unsigned char b) __banked
{
	return (unsigned char)(a + b + 1u);
}

unsigned char xmem_bk_888(unsigned char a, unsigned char b,
			 unsigned char c) __banked
{
	return (unsigned char)(a + b + c);
}

unsigned int xmem_bk_16(unsigned int a) __banked
{
	return (unsigned int)(a + 2u);
}

unsigned int xmem_bk_1616(unsigned int a, unsigned int b) __banked
{
	return (unsigned int)(a + a + a + b);
}

unsigned int xmem_bk_161616(unsigned int a, unsigned int b,
			    unsigned int c) __banked
{
	return (unsigned int)(a + b + c);
}

unsigned long xmem_bk_32(unsigned long a) __banked
{
	return a + 3ul;
}

unsigned long xmem_bk_3232(unsigned long a, unsigned long b) __banked
{
	return a + b;
}

unsigned long xmem_bk_323232(unsigned long a, unsigned long b,
			     unsigned long c) __banked
{
	return a + b + c;
}

/* A mixed call: 7 bytes of arguments, more than the three register pairs,
 * so the whole list is on the stack and the result comes back in DEHL. */
unsigned long xmem_bk_mix(unsigned char a, unsigned int b,
			  unsigned long c) __banked
{
	return c + (unsigned long)b + (unsigned long)a;
}

/* A banked call from far code: the trampoline runs with the aperture
 * already open onto segment 1, so every level maps and restores the same
 * segment (the cached token, no syscall). */
unsigned int xmem_bk_rec(unsigned int n) __banked
{
	if (n == 0u) {
		return 0u;
	}
	return (unsigned int)(n + xmem_bk_rec(n - 1u));
}
