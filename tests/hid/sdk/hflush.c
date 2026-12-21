#include "kos.h"

/* Test-only injection at the same private exit hook as fopen. */
extern void (*kos_stream_flush)(void);

volatile unsigned char phase;

void marker(void)
{
	++phase;
}

static void stream_hook(void)
{
	/* This marker must follow the pending prefix on the terminal. */
	marker();
	if (xfree(0x1234) == -KOS_EINVAL)
		(void)console_write("second\n", 7);
}

int main(void)
{
	(void)console_write("first-", 6);
	kos_stream_flush = stream_hook;
	return 73;
}
