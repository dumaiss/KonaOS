/**
 * sdcc_arith.c: SDK implementation/contracts. Public declarations own
 * caller-facing behavior; definitions document local state and ordering.
 */

#include "kos/types.h"

unsigned long kos_divulong(unsigned long a, unsigned long b);
unsigned long kos_modulong(unsigned long a, unsigned long b);
/* Ends the program. The result type is only here so that `return` makes it a
 * jump: after a call SDCC would save its registers, 88 bytes. */
unsigned long kos_div_zero(void);

/**
 * Perform32 shift/subtract iterations without recursive compiler division.
 * Return quotient/remainder of unsigned32 operands; arithmetic follows target
 * unsigned wrap. Divisor0 ends the program with status129, as with 16 bits.
 */
unsigned long kos_divulong(unsigned long a, unsigned long b)
{
	unsigned long q = 0;
	unsigned long r = 0;
	unsigned char i;

	if (b == 0uL) {
		return kos_div_zero();
	}
	for (i = 0; i < 32u; ++i) {
		r = (unsigned long)((r << 1) | (a >> 31));
		a = (unsigned long)(a << 1);
		q = (unsigned long)(q << 1);
		if (r >= b) {
			r = (unsigned long)(r - b);
			q = (unsigned long)(q | 1uL);
		}
	}
	return q;
}

/**
 * Perform32 shift/subtract iterations without recursive compiler division.
 * Return quotient/remainder of unsigned32 operands; arithmetic follows target
 * unsigned wrap. Divisor0 ends the program with status129, as with 16 bits.
 */
unsigned long kos_modulong(unsigned long a, unsigned long b)
{
	unsigned long r = 0;
	unsigned char i;

	if (b == 0uL) {
		return kos_div_zero();
	}
	for (i = 0; i < 32u; ++i) {
		r = (unsigned long)((r << 1) | (a >> 31));
		a = (unsigned long)(a << 1);
		if (r >= b) {
			r = (unsigned long)(r - b);
		}
	}
	return r;
}
