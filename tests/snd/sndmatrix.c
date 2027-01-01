/* Format-isolated tick timing; host supplies rate-stamped streams. */
#include "kos.h"
#include "kos/snd.h"
#include "kos/reader.h"
#include "kos/sound.h"
#include "snd_private.h"
static struct snd_info info;
static const uint8_t voices[12] = {0,1,2,4,5,6,8,9,10,12,13,14};
int main(int argc, char **argv)
{
	kos_reader_t reader;
	kos_handle_source_t source;
	snd_instrument_simple_t instrument;
	uint16_t tick;
	uint8_t voice;
	int result;
	if (argc != 4) return 1;
	result = snd_open();
	if (result == 0) result = snd_get_info(&info);
	if (result == 0) result = snd_set_rate(argv[1][0] == '5' ? 50u : 60u);
	if (result == 0) result = snd_set_output(argv[2][0] == '1' ? SND_OUTPUT_BATCH : SND_OUTPUT_DIRECT);
	if (result < 0) return 1;
	if (argv[0][0] == 'm') {
		memset(&instrument, 0, sizeof(instrument));
		instrument.peak_level = instrument.sustain_level = 255u;
		instrument.attack_ticks = 8u; instrument.release_ticks = 8u;
		instrument.gate_ticks = 64u;
		(void)snd_define_instrument(0u, &instrument);
		for (voice=0u;voice<12u;++voice)
			if (snd_note_on(voices[voice], SND_C4+voice, 0u)) return 1;
	} else {
		source.handle = open(argv[3], KFS_O_READ);
		if ((int)source.handle < 0) return 1;
		result = kos_reader_from_handle(&reader, &source);
		if (argv[0][0] == 'z') {
			if (result == 0) result = snd_ztr_open(&reader);
			if (result == 0) result = snd_ztr_prepare();
			while (result == SND_NEED_MORE) result = snd_ztr_prepare();
			if (result == 0) result = snd_ztr_play();
		} else {
			if (result == 0) result = snd_zvg_open(&reader, 0u);
			if (result == 0) result = snd_zvg_prepare();
			if (result == 0) result = snd_zvg_play();
		}
		if (result < 0) return 1;
	}
	for (tick=0u;tick<120u;++tick) {
		sound_out(info.dac_port, 0xA5u);
		(void)snd_tick(1u);
		sound_out(info.dac_port, 0xA5u);
		(void)snd_service();
	}
	printf("sndmatrix: PASS rate %u overruns %u\r\n",snd_tick_rate(),snd_overruns);
	snd_ztr_close(); snd_zvg_close(); snd_close();
	return 0;
}
