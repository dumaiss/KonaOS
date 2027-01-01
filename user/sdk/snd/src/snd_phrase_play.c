/* Borrowed resident tone programs use the existing assembly engine. */
#include "kos.h"
#include "snd_private.h"

static int valid(const uint8_t *program, uint16_t bytes)
{
	uint16_t p = 0u;
	uint8_t immediate = 0u, silent = 0u;
	while (p < bytes) {
		uint8_t op = program[p++];
		if (op == SND_P_END)
			return p == bytes && silent ? 0 : -KOS_EINVAL;
		if (op == SND_P_PERIOD) {
			if (++immediate > 4u || bytes - p < 2u || program[p + 1u] > 3u)
				return -KOS_EINVAL;
			p += 2u;
			silent = 0u;
		} else if (op == SND_P_ATTEN) {
			if (++immediate > 4u || p == bytes) return -KOS_EINVAL;
			silent = program[p++] == 0u;
		} else if (op == SND_P_WAIT8 || op == SND_P_WAIT16) {
			uint16_t wait;
			if (p == bytes) return -KOS_EINVAL;
			wait = program[p++];
			if (op == SND_P_WAIT16) {
				if (p == bytes) return -KOS_EINVAL;
				wait |= (uint16_t)program[p++] << 8;
			}
			if (wait == 0u) return -KOS_EINVAL;
			immediate = silent = 0u;
		} else return -KOS_EINVAL;
	}
	return -KOS_EINVAL;
}

int snd_phrase_start(snd_voice_t voice, const uint8_t *program, uint16_t bytes)
{
	int result = snd_tone_voice_usable(voice);
	if (result < 0) return result;
	if (snd_voice_active[voice] != 0u) return -KOS_EBUSY;
	if (program == (const uint8_t *)0 || bytes == 0u) return -KOS_EINVAL;
#ifdef __SDCC
	/* Ordinary resident application region; lifetime/mapping is caller-owned. */
	if ((uint16_t)program < 0x0100u || (uint16_t)program >= 0xE000u ||
	    bytes > 0xE000u - (uint16_t)program) return -KOS_EINVAL;
#endif
	result = valid(program, bytes);
	if (result < 0) return result;
	snd_phrase_publish(voice, program);
	return 0;
}

int snd_phrase_stop(snd_voice_t voice)
{
	if (snd_handle == 0) return -KOS_ENODEV;
	if (voice >= SND_VOICE_COUNT || (voice & 3u) == 3u) return -KOS_EINVAL;
	if (snd_voice_active[voice] && !snd_phrase_owned[voice]) return -KOS_EBUSY;
	if (snd_reserved_voices & (uint16_t)(1u << voice)) return -KOS_EBUSY;
	snd_phrase_publish(voice, (const uint8_t *)0);
	return 0;
}
