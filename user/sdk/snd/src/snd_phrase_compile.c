/* Caller-buffer compilation stays wholly in foreground. */
#include "kos.h"
#include "snd_private.h"

static int compile(const snd_phrase_event_t *events, uint16_t count,
		   const struct snd_instrument_simple *instrument,
		   uint8_t *buffer, uint16_t *written)
{
	uint16_t i, size = 0u, part;
	int result;

	for (i = 0u; i < count; ++i) {
		const snd_phrase_event_t *event = &events[i];
		if (event->kind == SND_PHRASE_NOTE && snd_custom_table != (const uint16_t *)0 &&
		    snd_custom_table[event->note < SND_NOTE_COUNT ? event->note : 0u] > 1023u)
			return -KOS_EINVAL;
		if (event->ticks == 0u || event->kind > SND_PHRASE_REST ||
		    (event->kind == SND_PHRASE_NOTE && event->note >= SND_NOTE_COUNT) ||
		    (event->kind == SND_PHRASE_REST && event->note != 0u))
			return -KOS_EINVAL;
		if (event->kind == SND_PHRASE_REST) {
			part = event->ticks <= 255u ? 4u : 5u;
			if (size > 65532u - part) return -KOS_EINVAL;
			if (buffer != (uint8_t *)0) {
				buffer[size] = SND_P_ATTEN;
				buffer[size + 1u] = 0u;
				buffer[size + 2u] = event->ticks <= 255u ? SND_P_WAIT8 : SND_P_WAIT16;
				buffer[size + 3u] = (uint8_t)event->ticks;
				if (part == 5u) buffer[size + 4u] = (uint8_t)(event->ticks >> 8);
			}
		} else {
			result = snd_compile_note_event((uint8_t *)0, 0u, &part,
					 event->note, event->ticks, instrument, 1u);
			if (result < 0 || part == 0u) return -KOS_EINVAL;
			--part; /* retain note silence, replace its END with next event */
			if (size > 65532u - part) return -KOS_EINVAL;
			if (buffer != (uint8_t *)0) {
				uint16_t ignored;
				(void)snd_compile_note_event(buffer + size, part + 1u,
					&ignored, event->note, event->ticks, instrument, 1u);
			}
		}
		size += part;
	}
	if (buffer != (uint8_t *)0) {
		buffer[size] = SND_P_ATTEN;
		buffer[size + 1u] = 0u;
		buffer[size + 2u] = SND_P_END;
	}
	*written = size + 3u;
	return 0;
}

int snd_phrase_compile(const snd_phrase_event_t *events, uint16_t count,
		       uint8_t instrument, uint8_t *buffer,
		       uint16_t capacity, uint16_t *written)
{
	uint16_t bytes;
	int result;
	if (written == (uint16_t *)0) return -KOS_EINVAL;
	*written = 0u;
	if (count > 16383u || (count != 0u && events == (const snd_phrase_event_t *)0) ||
	    instrument >= SND_INSTRUMENTS || !snd_instrument_defined[instrument] ||
	    snd_instruments[instrument].kind != SND_INSTR_TONE)
		return -KOS_EINVAL;
	result = compile(events, count, &snd_instruments[instrument], (uint8_t *)0, &bytes);
	if (result < 0) return result;
	if (buffer != (uint8_t *)0) {
		if (capacity < bytes) return -KOS_ENOSPC;
		result = compile(events, count, &snd_instruments[instrument], buffer, &bytes);
		if (result < 0) return result;
	}
	*written = bytes;
	return 0;
}
