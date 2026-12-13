/* Target parser cost and target-width boundary/canary probe. */
#include "kos.h"
#include "kos/snd.h"
#include "kos/sound.h"
static snd_phrase_event_t events[8];
int main(void)
{
	struct ksound_info info;
	uint16_t written, offset;
	int handle = sound_open(1u);
	int result;
	if (handle < 0 || sound_info(handle, &info) < 0) return 1;
	sound_out(info.dac_port, 0xA5u);
	result = snd_phrase_parse("c4@4 e4@4 g4@4 | ~@4 c5@8", 4u, events, 8u,
				  &written, &offset);
	sound_out(info.dac_port, 0xA5u);
	if (result || written != 5u || offset != 65535u) return 1;
	memset(events, 0xA5u, sizeof(events));
	if (snd_phrase_parse("c4@65536", 1u, events, 8u, &written, &offset) != -KOS_EINVAL ||
	    written != 0u || offset != 0u || ((uint8_t *)events)[0] != 0xA5u) return 1;
	(void)sound_close(handle);
	console_puts("sndparse: PASS tokens 5\r\n");
	return 0;
}
