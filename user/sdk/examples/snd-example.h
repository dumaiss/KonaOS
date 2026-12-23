/* Shared example timer: foreground services sources, callback only advances ticks. */
#ifndef SND_EXAMPLE_H
#define SND_EXAMPLE_H
#include "kos.h"
#include "kos/snd.h"
#include "kos/timer.h"
#include "kos/event.h"
extern volatile uint16_t snd_example_ticks;
void snd_example_event(unsigned int count, unsigned int missed);
static int snd_example_timer;
static int snd_example_begin(void)
{
	uint32_t period;
	int result;
	idle();
	snd_example_ticks = 0u;
	snd_example_timer = timer_open();
	if (snd_example_timer < 0) return snd_example_timer;
	result = snd_timer_period(&period);
	if (result == 0) result = notify(snd_example_timer, snd_example_event);
	if (result == 0) result = timer_event(snd_example_timer, (uint16_t)period);
	if (result < 0) {
		(void)timer_event(snd_example_timer, 0u);
		(void)notify(snd_example_timer, (kos_event_handler_t)0);
		(void)unbind((uint8_t)snd_example_timer);
		snd_example_timer = -1;
	}
	return result;
}
static void snd_example_end(void)
{
	if (snd_example_timer >= 0) {
		(void)timer_event(snd_example_timer, 0u);
		(void)notify(snd_example_timer, (kos_event_handler_t)0);
		(void)unbind((uint8_t)snd_example_timer);
	}
}
#ifndef SND_EXAMPLE_SERVICE
#define SND_EXAMPLE_SERVICE snd_service
#endif
static void snd_example_wait(uint16_t ticks)
{
	uint16_t start = snd_example_ticks;
	while ((uint16_t)(snd_example_ticks - start) < ticks) {
		(void)SND_EXAMPLE_SERVICE();
		idle();
	}
}
#endif
