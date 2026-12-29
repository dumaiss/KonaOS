/* KonaOS namespace acceptance: output and the one-line call helper shared
 * by the client programs (test artifact).  Output goes to SIO B through
 * ns_putc (tests/ns/nscall.asm). */

#include "ns_client.h"

struct ns_msg ns_last;

int ns_handle_ok(int handle)
{
	return handle > 0 && handle < 256 && NS_HANDLE_ROW(handle) < NS_ROWS &&
	       NS_HANDLE_GEN(handle) != 0u;
}

int ns_simple(unsigned char handle, unsigned char op, unsigned int de)
{
	ns_last.op = op;
	ns_last.pad = 0u;
	ns_last.de = de;
	ns_last.hl = 0u;
	ns_last.buffer = 0u;
	ns_last.word = 0u;
	ns_last.reply_de = 0u;
	ns_last.reply_bc = 0u;
	return ns_call(handle, &ns_last);
}

void ns_puts(const char *s)
{
	while (*s != '\0') {
		ns_putc(*s++);
	}
}

void ns_dec(int value)
{
	char digits[6];
	unsigned char n = 0u;
	unsigned int magnitude;

	if (value < 0) {
		ns_putc('-');
		magnitude = (unsigned int)(-value);
	} else {
		magnitude = (unsigned int)value;
	}
	do {
		digits[n++] = (char)('0' + magnitude % 10u);
		magnitude /= 10u;
	} while (magnitude != 0u);
	while (n != 0u) {
		ns_putc(digits[--n]);
	}
}

void ns_hex(unsigned int value)
{
	static const char hex[] = "0123456789ABCDEF";
	unsigned char shift = 16u;

	do {
		shift = (unsigned char)(shift - 4u);
		ns_putc(hex[(value >> shift) & 0x0Fu]);
	} while (shift != 0u);
}

void ns_line(const char *label, int value)
{
	ns_puts(label);
	ns_dec(value);
	ns_puts("\r\n");
}
