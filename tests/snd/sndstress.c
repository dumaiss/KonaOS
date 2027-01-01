/* Timer ZTR while foreground renders complete 128-glyph 4x6 rows. */
#include "kos.h"
#include "kos/snd.h"
#include "kos/reader.h"
#include "kos/timer.h"
#include "kos/event.h"
#include "kos/gfx.h"
#include "snd_private.h"
extern volatile uint16_t ticks;
extern volatile uint16_t missed_events;
extern void on_timer(unsigned int count, unsigned int missed);
static char row[129];
int main(int argc, char **argv)
{
	unsigned int file;
	kos_handle_source_t source;
	kos_reader_t reader;
	struct snd_ztr_status status;
	struct gfx_text_style style;
	uint16_t rows = 0u;
	uint32_t period;
	uint8_t i;
	int timer, result;
	if (argc != 3) return 1;
	file = open(argv[0], KFS_O_READ);
	if ((int)file < 0) return 1;
	source.handle = file;
	result = kos_reader_from_handle(&reader, &source);
	if (result == 0) result = snd_open();
	if (result == 0) result = snd_set_output(argv[2][0] == '1' ? SND_OUTPUT_BATCH : SND_OUTPUT_DIRECT);
	if (result == 0) result = snd_ztr_open(&reader);
	if (result == 0) result = snd_ztr_prepare();
	while (result == SND_NEED_MORE) result = snd_ztr_prepare();
	if (result == 0) result = snd_ztr_play();
	if (result == 0) result = gfx_open();
	if (result == 0) result = gfx_set_mode(GFX_MODE_512x212_16);
	if (result < 0) return 1;
	style.fg = 15u; style.bg = 0u; style.flags = 0u; style.font = GFX_FONT_4X6;
	for (i = 0u; i < 128u; ++i) row[i] = (char)('A' + (i & 15u));
	row[128] = 0;
	idle();
	timer = timer_open();
	if (timer < 0) return 1;
	/* Test rate replaces only the timer cadence; song transport remains current. */
	period = argv[1][0] == '6' ? 651u : 781u;
	result = notify(timer, on_timer);
	if (result == 0) result = timer_event(timer, (uint16_t)period);
	/* round(39062.5/rate), matching snd_timer_period. */
	if (result < 0) return 1;
	while (ticks < 600u) {
		(void)snd_ztr_service();
		if (gfx_text(0u, (uint16_t)((rows % 32u) * 6u), row, &style) < 0) return 1;
		++rows;
		idle();
	}
	(void)timer_event(timer, 0u);
	(void)notify(timer, (kos_event_handler_t)0);
	(void)unbind((uint8_t)timer);
	(void)snd_ztr_get_status(&status);
	gfx_close(); snd_ztr_close(); snd_close(); (void)close(file);
	printf("sndstress: ticks %u rows %u underruns %u overruns %u missed %u\r\n",
	       ticks, rows, status.underruns, snd_overruns, missed_events);
	return status.underruns != 0u || snd_overruns != 0u || missed_events != 0u;
}
