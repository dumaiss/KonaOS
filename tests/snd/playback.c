#include "kos.h"
#include "kos/snd.h"
#include "playback.h"

volatile unsigned char playback_playing;
volatile unsigned int playback_events;

void playback_on_timer(unsigned int count, unsigned int missed)
{
	(void)missed;
	if (count != 0u && playback_playing != 0u) {
		(void)snd_tick((uint16_t)count);
		playback_events = (unsigned int)(playback_events + count);
	}
}

int playback_stall_read_at(void *context, uint32_t offset, void *dst,
			   uint16_t requested)
{
	struct playback_stall *stall = (struct playback_stall *)context;

	if (stall->left != 0u &&
	    (uint32_t)(offset + (uint32_t)requested) > stall->at) {
		--stall->left;
		++stall->served;
		return 0;
	}
	return stall->inner.read_at(stall->inner.context, offset, dst, requested);
}
