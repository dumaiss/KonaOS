/* The timer callback and its transitive callees must be permanent. */
#include "kos.h"
#include "zones.h"

const uint16_t console_window[2] = {ZONE_EXEC_BASE, ZONE_EXEC_BASE + ZONE_EXEC_SIZE};
#include "kos/snd.h"

volatile unsigned char playing;
volatile unsigned int timer_event_count;
volatile unsigned int missed_event_count;

void on_timer_event(unsigned int count, unsigned int missed)
{
	missed_event_count = (unsigned int)(missed_event_count + missed);
	if (count != 0u && playing != 0u) {
		(void)snd_tick_ztr((uint16_t)count);
		timer_event_count = (unsigned int)(timer_event_count + count);
	}
}
