/* This callback and the code it reaches stay mapped during playback. */
#include "kos.h"
#include "kos/snd.h"

volatile uint16_t snd_example_ticks;

/** Advance the sound engine without service or presentation calls. */
void snd_example_event(unsigned int count, unsigned int missed)
{
	(void)missed;
	(void)snd_tick(count);
	snd_example_ticks += count;
}
