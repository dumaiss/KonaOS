/* Minimal manual-only archive extraction/capacity consumer. */
#include "kos.h"
#include "kos/snd.h"
int main(void)
{
	snd_instrument_simple_t instrument;
	memset(&instrument, 0, sizeof(instrument));
	instrument.peak_level = instrument.sustain_level = 200u;
	instrument.gate_ticks = 8u;
	if (snd_define_instrument(0u, &instrument) || snd_open()) return 1;
	(void)snd_note_for(0u, SND_C4, 8u, 0u);
	(void)snd_tick(1u);
	snd_close();
	console_puts("sndmanual: PASS\r\n");
	return 0;
}
