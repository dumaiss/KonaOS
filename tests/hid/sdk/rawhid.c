#include "kos.h"
#include "kos/keyboard.h"
#include "kos/mouse.h"

int results[32];
unsigned char burst[20];
struct mouse_report report;
struct mouse tracker;
volatile unsigned char phase;

void marker(void)
{
	++phase;
}

int main(void)
{
	int k = keyboard_open();
	int m = mouse_open();
	unsigned char i;

	if (k < 0 || m < 0)
		return 1;
	results[0] = k;
	results[1] = m;
	marker();
	results[2] = keyboard_poll(k);
	results[3] = keyboard_getc(k);
	results[4] = keyboard_read(k, burst, 20);
	marker();
	/* Even a narrowing alias must never consume input or close a channel. */
	results[5] = keyboard_getc(k + 256);
	results[6] = keyboard_close(k + 256);
	results[7] = keyboard_read(k, 0, 1);
	results[8] = keyboard_read(k, 0, 0);
	results[9] = keyboard_read(k, burst, 4097);
	results[10] = keyboard_read(k, (unsigned char *)0xDFFF, 2);
	results[11] = mouse_read(m + 256, &report);
	marker();
	results[12] = keyboard_poll(k);
	results[13] = keyboard_poll(k);
	marker();
	results[14] = keyboard_getc(k);
	results[15] = keyboard_getc(k);
	results[16] = keyboard_read(k, burst + 2, 18);
	results[17] = keyboard_poll(k);
	marker();
	/* One malformed reply. Mouse input remains usable during key backoff. */
	results[18] = keyboard_getc(k);
	results[19] = mouse_read(m, &report);
	for (i = 0; i < 4; ++i)
		results[20 + i] = keyboard_poll(k);
	marker();
	results[24] = keyboard_getc(k);
	mouse_init(&tracker, m, 100, 100);
	results[25] = mouse_track(&tracker);
	results[26] = mouse_track(&tracker);
	marker();
	results[27] = unbind((unsigned char)m);
	results[28] = keyboard_close(k);
	results[29] = keyboard_poll(k);
	results[30] = keyboard_close(k);
	marker();
	return 0;
}
