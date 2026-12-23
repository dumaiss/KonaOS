/* Foreground ownership model for host API validation; no tick timing claim. */
#define main host_snd_main
#include "host_snd.c"
#undef main
void snd_phrase_publish(uint8_t voice, const uint8_t *program)
{
	snd_phrase_owned[voice] = program != (const uint8_t *)0;
	snd_voice_active[voice] = snd_phrase_owned[voice];
}
