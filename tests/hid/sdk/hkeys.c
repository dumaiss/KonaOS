#include "kos.h"
#include "kos/key.h"
#include "kos/keyboard.h"

int results[20];
volatile unsigned char phase;

void marker(void)
{
	++phase;
}

int main(void)
{
	int k = keyboard_open();

	if (k < 0)
		return 1;
	marker();
	results[0] = key_pending();
	marker();
	results[1] = key_pending();
	results[2] = key_pending();
	results[3] = key_poll();
	results[4] = key_poll();
	marker();
	results[5] = key_poll();
	results[6] = key_poll();
	marker();
	results[7] = key_pending();
	results[8] = key_poll();
	results[9] = key_poll();
	results[10] = key_poll();
	marker();
	results[14] = key_poll();
	results[15] = key_poll();
	marker();
	results[11] = key_poll();
	results[12] = keyboard_getc(k);
	results[13] = keyboard_close(k);
	marker();
	return 0;
}
