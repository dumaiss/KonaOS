/* Manual chord followed by a timer-driven caller-buffer phrase. */
#include "snd-example.h"
static snd_phrase_event_t events[16];
static uint8_t program[512];
int main(void)
{
	snd_instrument_simple_t instrument;
	uint16_t count, offset, bytes = 0u;
	int result;
	memset(&instrument, 0, sizeof(instrument));
	instrument.kind = SND_INSTR_TONE;
	instrument.peak_level = instrument.sustain_level = 200u;
	instrument.gate_ticks = 20u;
	instrument.release_ticks = 3u;
	result = snd_define_instrument(0u, &instrument);
	if (result == 0) result = snd_open();
	if (result == 0) result = snd_note_on(0u, SND_C4, 0u);
	if (result == 0) result = snd_note_on(1u, SND_E4, 0u);
	if (result == 0) result = snd_note_on(2u, SND_G4, 0u);
	if (result == 0) result = snd_example_begin();
	if (result < 0) { snd_close(); return 1; }
	snd_example_wait(24u);
	(void)snd_voice_silence(0u);
	(void)snd_voice_silence(1u);
	(void)snd_voice_silence(2u);
	result = snd_phrase_parse("c4@4 e4@4 g4@4 | ~@4 c5@8", 4u,
				  events, 16u, &count, &offset);
	if (result == 0) result = snd_phrase_compile(events, count, 0u,
					program, sizeof(program), &bytes);
	if (result == 0) result = snd_phrase_start(0u, program, bytes);
	if (result == 0) snd_example_wait(64u);
	(void)snd_phrase_stop(0u);
	snd_example_end();
	snd_close();
	console_puts(result == 0 ? "snd-notes: PASS\r\n" :
		     "snd-notes: FAIL\r\n");
	return result != 0;
}
