/* Permanent callback closure; no foreground reader or graphics calls. */
#include "kos.h"
#include "kos/snd.h"
volatile uint16_t ticks;
volatile uint16_t missed_events;
void on_timer(unsigned int count, unsigned int missed)
{
	missed_events += missed;
	(void)snd_tick_ztr(count);
	ticks += count;
}
