/* Tracker outcome fixture; diagnostic text is retained for trace consumers. */
#include "kos.h"
#include "kos/sound.h"
#include "kos/reader.h"
#include "kos/snd.h"
#include "kos/event.h"
#include "kos/timer.h"
#include "snd_private.h"

static struct snd_info info;

static void marker(void)
{
	sound_out(info.dac_port, 0xA5u);
}

static int open_card(void)
{
	if (snd_open() < 0) {
		printf("sndtest: open failed\r\n");
		return 1;
	}
	if (snd_get_info(&info) < 0) {
		printf("sndtest: info failed\r\n");
		return 1;
	}
	return 0;
}

/* The held chord: instant attack, full level, no release. */
static void define_chord(void)
{
	snd_instrument_simple_t chord = {
		.kind = SND_INSTR_TONE, .peak_level = 255, .gate_ticks = 200,
		.attack_ticks = 0, .decay_ticks = 0, .sustain_level = 255,
		.release_ticks = 0, .noise_mode = 0, .noise_rate = 0,
	};

	snd_define_instrument(0, &chord);
}

static unsigned int zvg_chip_from(const char *text)
{
	unsigned int chip = 0u;

	while (*text >= '0' && *text <= '9') {
		chip = chip * 10u + (unsigned int)(*text - '0');
		++text;
	}
	return chip;
}

static int timed_start(int *timer, kos_event_handler_t handler)
{
	uint32_t period;
	int result;

	idle(); /* prime idle()'s timer probe before the events start */
	*timer = timer_open();
	if (*timer < 0) {
		return *timer;
	}
	result = snd_timer_period(&period);
	if (result == 0) {
		result = notify(*timer, handler);
	}
	if (result == 0) {
		result = timer_event(*timer, (unsigned int)period);
	}
	if (result < 0) {
		(void)notify(*timer, (kos_event_handler_t)0);
		(void)unbind((unsigned char)*timer);
	}
	return result;
}

static void timed_stop(int timer)
{
	(void)timer_event(timer, 0u);
	(void)notify(timer, (kos_event_handler_t)0);
	(void)unbind((unsigned char)timer);
}

/* ---- ztr: the song player, one marker-framed tick at a time ----
 * (the harness splits the writes by the marker).  `ztrstall` wraps
 * the reader in a fake that stalls every read past an offset: the
 * current order plays out, the engine underruns muted at the next
 * order change, and service resumes it at that order's first row.
 * `ztr FILE timed` paces the song by the timer, as zvg does.
 * `ztrload` drains the order buffers in the foreground, printing a
 * per-order checksum; `ztrdump` prints the engine's channel state
 * after every tick, in the oracle's text (a debug export, only
 * here); `ztrpause` frames pause/resume/stop for the harness.
 */

struct ztr_stall {
	kos_reader_t inner;
	unsigned int at;
	unsigned int left;
	unsigned int served;
};

static int ztr_stall_read_at(void *context, uint32_t offset, void *dst,
			     uint16_t requested)
{
	struct ztr_stall *stall = (struct ztr_stall *)context;

	if (stall->left != 0u &&
	    (uint32_t)(offset + (uint32_t)requested) > stall->at) {
		--stall->left;
		++stall->served;
		return 0; /* deliver nothing: the queue drains */
	}
	return stall->inner.read_at(stall->inner.context, offset, dst,
				    requested);
}

static int ztr_open_source(const char *path, kos_reader_t *reader,
			   struct ztr_stall *stall)
{
	/* The handle adapter borrows this: it must outlive the reader,
	 * which lives until snd_ztr_close. */
	static kos_handle_source_t source;
	unsigned int handle;

	handle = open(path, KFS_O_READ);
	if ((int)handle < 0) {
		return (int)handle;
	}
	source.handle = handle;
	if (kos_reader_from_handle(reader, &source) != 0) {
		return -KOS_EIO;
	}
	if (stall != (struct ztr_stall *)0) {
		kos_reader_t wrapped;

		stall->inner = *reader;
		wrapped.context = stall;
		wrapped.read_at = ztr_stall_read_at;
		wrapped.size = reader->size;
		*reader = wrapped;
	}
	return 0;
}

static void ztr_play_loop(void)
{
	struct snd_ztr_status status;
	unsigned int ticks = 0u;

	for (;;) {
		(void)snd_ztr_get_status(&status);
		if (status.state == SND_ZTR_DONE ||
		    status.state == SND_ZTR_ERROR || ticks > 30000u) {
			break;
		}
		marker();
		(void)snd_tick(1u);
		marker();
		(void)snd_service();
		++ticks;
	}
	(void)snd_ztr_get_status(&status);
	printf("sndtest: ztr PASS state %u ticks %u underruns %u "
	       "order %u row %u\r\n",
	       (unsigned int)status.state, ticks,
	       (unsigned int)status.underruns,
	       (unsigned int)status.order, (unsigned int)status.row);
}

/* The paced player: the timer ticks, the foreground services and
 * waits. */
static volatile unsigned char ztr_playing;
static volatile unsigned int ztr_events;

static void ztr_on_timer(unsigned int count, unsigned int missed)
{
	(void)missed;
	if (count != 0u && ztr_playing != 0u) {
		(void)snd_tick((uint16_t)count);
		ztr_events = (unsigned int)(ztr_events + count);
	}
}

static int ztr_play_timed(void)
{
	struct snd_ztr_status status;
	int timer;
	int result;

	result = timed_start(&timer, ztr_on_timer);
	if (result < 0) {
		printf("sndtest: ztr timer %d\r\n", result);
		return 1;
	}
	ztr_playing = 1u;
	for (;;) {
		(void)snd_service();
		(void)snd_ztr_get_status(&status);
		if (status.state != SND_ZTR_PLAYING &&
		    status.state != SND_ZTR_UNDERRUN) {
			break;
		}
		idle();
	}
	ztr_playing = 0u;
	timed_stop(timer);
	printf("sndtest: ztr PASS %u %u %u\r\n",
	       (unsigned int)status.state, ztr_events,
	       (unsigned int)status.underruns);
	return 0;
}

/* The stall mode: prepare, then stall every service read until the
 * queue has drained.  As soon as the engine reports the underrun the
 * source recovers, service publishes the due row, and one resumed
 * tick consumes that exact row. */
/* The shared ZTR preamble: the card, the source, open, prepare, and
 * play when asked; one diagnostic per step. */
static int ztr_begin(const char *path, kos_reader_t *reader,
		     struct ztr_stall *stall, const char *what,
		     unsigned int want_play)
{
	int result;

	if (open_card() != 0) return 1;
	result = ztr_open_source(path, reader, stall);
	if (result < 0) {
		printf("sndtest: %s open %d\r\n", what, result);
		snd_close();
		return 1;
	}
	result = snd_ztr_open(reader);
	if (result != 0) {
		printf("sndtest: %s refused %d\r\n", what, result);
		snd_close();
		return 1;
	}
	result = snd_ztr_prepare();
	if (result != 0 && result != SND_NEED_MORE) {
		printf("sndtest: %s prepare %d\r\n", what, result);
		snd_ztr_close();
		snd_close();
		return 1;
	}
	if (want_play != 0u) {
		result = snd_ztr_play();
		if (result != 0) {
			snd_ztr_close();
			snd_close();
			return 1;
		}
	}
	return 0;
}

static int mode_ztr(const char *path, unsigned int batch, unsigned int step,
		    unsigned int stall, unsigned int pause_mode,
		    unsigned int timed)
{
	kos_reader_t reader;
	struct ztr_stall fake;
	struct snd_ztr_status status;
	unsigned int ticks = 0u;
	int result;

	(void)step;
	snd_set_output(batch ? SND_OUTPUT_BATCH : SND_OUTPUT_DIRECT);
	fake.at = 0u;
	fake.left = 0u;
	fake.served = 0u;
	fake.inner.context = (void *)0;
	fake.inner.read_at = (kos_read_at_fn)0;
	fake.inner.size = 0u;
	result = ztr_begin(path, &reader, stall ? &fake : 0, "ztr", 1u);
	if (result != 0) {
		return 1;
	}
	/* The stall engages after the start order: prepare's reads are
	 * served, then every read past `at` fails, so the next refill
	 * errors and the engine underruns at the order change. */
	if (stall != 0u) {
		fake.at = 120u;
		fake.left = 0xFFFFu;
	}
	if (pause_mode != 0u) {
		/* four framed ticks, pause, two silent framed ticks,
		 * resume, four framed ticks, stop */
		for (ticks = 0u; ticks < 4u; ++ticks) {
			marker();
			(void)snd_tick(1u);
			marker();
			(void)snd_service();
		}
		(void)snd_ztr_pause();
		for (ticks = 0u; ticks < 2u; ++ticks) {
			marker();
			(void)snd_tick(1u);
			marker();
		}
		(void)snd_ztr_resume();
		for (ticks = 0u; ticks < 4u; ++ticks) {
			marker();
			(void)snd_tick(1u);
			marker();
			(void)snd_service();
		}
		(void)snd_ztr_get_status(&status);
		printf("sndtest: ztr PASS state %u order %u row %u "
		       "tick %u\r\n",
		       (unsigned int)status.state,
		       (unsigned int)status.order,
		       (unsigned int)status.row,
		       (unsigned int)status.tick_in_row);
		snd_ztr_stop();
		snd_close();
		return 0;
	}
	if (stall != 0u) {
		unsigned char saw_underrun = 0u;
		unsigned char recovered = 0u;

		for (ticks = 0u; ticks < 384u; ++ticks) {
			marker();
			(void)snd_tick(1u);
			marker();
			(void)snd_ztr_get_status(&status);
			if (recovered != 0u) break;
			if (status.state == SND_ZTR_UNDERRUN) {
				saw_underrun = 1u;
				fake.left = 0u;
			}
			(void)snd_service();
			(void)snd_ztr_get_status(&status);
			if (saw_underrun != 0u &&
			    status.state == SND_ZTR_PLAYING) {
				recovered = 1u;
			}
		}
		printf("sndtest: ztr PASS state %u ticks %u underruns %u "
		       "order %u row %u\r\n",
		       (unsigned int)status.state, ticks,
		       (unsigned int)status.underruns,
		       (unsigned int)status.order, (unsigned int)status.row);
		printf("sndtest: ztrstall served %u\r\n", fake.served);
	} else if (timed != 0u) {
		(void)ztr_play_timed();
	} else {
		ztr_play_loop();
	}
	snd_ztr_stop();
	snd_close();
	return 0;
}

static uint16_t ztr_checksum_byte(uint16_t sum, uint8_t byte)
{
	sum = (uint16_t)((sum << 1) | (sum >> 15));
	sum = (uint16_t)(sum + byte);
	return sum;
}

static uint16_t ztr_buffer_end(const uint8_t *buffer)
{
	const uint8_t *entry = buffer;
	uint16_t end = SND_ZTR_ORDER_TABLE;
	unsigned int channel;

	for (channel = 0u; channel < SND_ZTR_CHANNELS;
	     ++channel, entry += 4u) {
		uint16_t stream_end = (uint16_t)entry[2] |
			((uint16_t)entry[3] << 8);

		if (stream_end > end) {
			end = stream_end;
		}
	}
	return end;
}

static int ztrload_reader(void)
{
	/* Drain the orders in the foreground, service publishing the next
	 * order, and checksum each order's buffered streams. */
	{
		uint16_t order;

		for (order = 0u; order < snd_ztr_order_count; ++order) {
			const uint8_t *buffer;
			uint16_t sum = 0u;
			uint16_t end;
			uint16_t byte;
			unsigned int waits = 0u;

			/* wait for the order's buffer to be published */
			while (snd_ztr_published != (uint8_t)order) {
				(void)snd_service();
				if (++waits > 10000u) {
					snd_ztr_close();
					return 1;
				}
			}
			buffer = (const uint8_t *)(uint16_t)
				snd_ztr_order_base[order & 1u];
			end = ztr_buffer_end(buffer);
			for (byte = SND_ZTR_ORDER_TABLE; byte < end; ++byte) {
				sum = ztr_checksum_byte(sum, buffer[byte]);
			}
			printf("sndtest: ztrload order %u checksum %04x\r\n",
			       (unsigned int)order, (unsigned int)sum);
			snd_ztr_consumed = (uint8_t)order;
			(void)snd_service();
		}
		printf("sndtest: ztrload PASS\r\n");
		snd_ztr_close();
		return 0;
	}
}

static int mode_ztrload(const char *path)
{
	kos_reader_t reader;
	int result;

	result = ztr_begin(path, &reader, (struct ztr_stall *)0,
			   "ztrload", 0u);
	if (result != 0) {
		return 1;
	}
	result = ztrload_reader();
	snd_close();
	return result;
}

/* Marker windows for the deferred producer budgets: open/validate, then
 * one foreground service call (the back buffer's refill). */
static int mode_ztrbudget(const char *path)
{
	kos_reader_t reader;
	int result;

	if (open_card() != 0) return 1;
	result = ztr_open_source(path, &reader, (struct ztr_stall *)0);
	if (result < 0) return 1;
	marker();
	result = snd_ztr_open(&reader);
	marker();
	if (result != 0) return 1;
	result = snd_ztr_prepare();
	if (result != 0 && result != SND_NEED_MORE) return 1;
	marker();
	(void)snd_service();
	marker();
	console_puts("sndtest: ztrbudget PASS\r\n");
	snd_ztr_close();
	snd_close();
	return 0;
}

static int mode_ztrdump(const char *path, unsigned int ticks)
{
	kos_reader_t reader;
	unsigned int tick;
	unsigned int channel;
	int result;

	result = ztr_begin(path, &reader, (struct ztr_stall *)0,
			   "ztrdump", 1u);
	if (result != 0) {
		return 1;
	}
	/* The debug export, single pass: the markers bracket each tick
	 * (the harness attributes the writes by them), the service keeps
	 * the order buffers filled, and the per-tick channel state is
	 * printed
	 * in the oracle's text (ztr_trace SONG TICKS STATE), so one boot
	 * diffs both the register writes and the state. */
	for (tick = 0u; tick < ticks; ++tick) {
		marker();
		(void)snd_tick(1u);
		marker();
		(void)snd_service();
		for (channel = 0u; channel < SND_ZTR_CHANNELS; ++channel) {
			uint8_t *core = (uint8_t *)
				(uint16_t)((uint16_t)snd_ztr_core_page << 8);
			uint8_t base = (uint8_t)(channel << 4);
			uint16_t pitch = (uint16_t)core[base + ZC_PITCH_LO] |
				((uint16_t)core[base + ZC_PITCH_HI] << 8);
			unsigned int slot;
			uint16_t position[SND_ZTR_MACRO_SLOTS];

			for (slot = 0u; slot < SND_ZTR_MACRO_SLOTS;
			     ++slot) {
				uint8_t *page = (uint8_t *)(uint16_t)
					((uint16_t)snd_ztr_macro_page[slot] << 8);

				position[slot] =
					(uint16_t)page[base + ZM_POS_LO] |
					((uint16_t)page[base + ZM_POS_HI] << 8);
			}
			printf("tick %u: ch%u n=%02x v=%u p=%04x f=%02x "
			       "m=%04x %04x %04x %04x %04x\r\n",
			       tick, channel,
			       (unsigned int)core[base + ZC_NOTE],
			       (unsigned int)core[base + ZC_MACRO_VOL],
			       (unsigned int)pitch,
			       (unsigned int)core[base + ZC_FLAGS],
			       (unsigned int)position[0],
			       (unsigned int)position[1],
			       (unsigned int)position[2],
			       (unsigned int)position[3],
			       (unsigned int)position[4]);
		}
	}
	printf("sndtest: ztrdump PASS\r\n");
	snd_ztr_stop();
	snd_close();
	return 0;
}

static int mode_ztr_notes(const char *path)
{
	kos_reader_t reader;
	unsigned int voice;
	int result;
	int in_mask;
	int out_mask;

	result = ztr_begin(path, &reader, (struct ztr_stall *)0,
			   "ztrnotes", 0u);
	if (result != 0) {
		return 1;
	}
	define_chord();
	in_mask = -1;
	out_mask = -1;
	for (voice = 0u; voice < 16u; ++voice) {
		result = snd_note_on((snd_voice_t)voice, SND_C4, 0u);
		if ((snd_ztr_mask & (uint16_t)(1u << voice)) != 0u &&
		    in_mask == -1) {
			in_mask = result;
		}
		if ((snd_ztr_mask & (uint16_t)(1u << voice)) == 0u &&
		    out_mask == -1) {
			out_mask = result;
		}
	}
	printf("sndtest: ztrnotes busy %d\r\n", in_mask);
	printf("sndtest: ztrnotes other %d\r\n", out_mask);
	{
		static const uint8_t borrowed[] = {2u, 200u, 4u, 8u, 2u, 0u, 0u};
		uint8_t claimed = 0u;
		while (claimed < 16u && ((claimed & 3u) == 3u ||
		       (snd_ztr_mask & (uint16_t)(1u << claimed)) == 0u)) ++claimed;
		if (claimed < 16u) {
			int forward = snd_phrase_start(claimed, borrowed, sizeof(borrowed));
			snd_ztr_close();
			for (voice = 0u; voice < 16u; ++voice) (void)snd_voice_silence(voice);
			if (snd_phrase_start(claimed, borrowed, sizeof(borrowed)) != 0) return 1;
			result = snd_ztr_open(&reader);
			printf("sndtest: ztrphrase forward %d reverse %d\r\n", forward, result);
			if (forward != -KOS_EBUSY || result != -KOS_EBUSY ||
			    !snd_phrase_owned[claimed]) return 1;
			(void)snd_phrase_stop(claimed);
		}
	}
	snd_ztr_close();
	snd_close();
	return 0;
}

static int same(const char *left, const char *right)
{
	while (*left == *right) {
		if (*left == '\0') return 1;
		++left;
		++right;
	}
	return 0;
}

int main(int argc, char **argv)
{
	if (argv == (char **)0 || argc < 1) return 1;
	if (same(argv[0], "ztr") != 0 || same(argv[0], "ztrstall") != 0) {
		unsigned int stall = same(argv[0], "ztrstall") != 0;
		unsigned int batch = 0u;
		unsigned int step = 0u; /* 1 = step, 2 = timed */
		int i;

		if (argc < 2 || argc > 4) {
			console_puts("sndtest: usage: ztr FILE [batch] [step/timed]\r\n");
			return 1;
		}
		for (i = 2; i < argc; ++i) {
			if (same(argv[i], "batch") != 0) {
				batch = 1u;
			} else if (same(argv[i], "step") != 0) {
				step = 1u;
			} else if (same(argv[i], "timed") != 0) {
				step = 2u;
			} else {
				console_puts("sndtest: ztr: batch/step/timed\r\n");
				return 1;
			}
		}
		return mode_ztr(argv[1], batch, step, stall, 0u,
				step == 2u);
	}
	if (same(argv[0], "ztrpause") != 0 && argc >= 2 && argc <= 3) {
		unsigned int batch = 0u;

		if (argc == 3 && same(argv[2], "batch") != 0) {
			batch = 1u;
		} else if (argc == 3) {
			return 1;
		}
		return mode_ztr(argv[1], batch, 1u, 0u, 1u, 0u);
	}
	if (same(argv[0], "ztrload") != 0 && argc == 2) {
		return mode_ztrload(argv[1]);
	}
	if (same(argv[0], "ztrbudget") != 0 && argc == 2) {
		return mode_ztrbudget(argv[1]);
	}
	if (same(argv[0], "ztrdump") != 0 && argc == 3) {
		return mode_ztrdump(argv[1], zvg_chip_from(argv[2]));
	}
	if (same(argv[0], "ztrnotes") != 0 && argc == 2) {
		return mode_ztr_notes(argv[1]);
	}
	console_puts("sndtest: unknown ZTR mode\r\n");
	return 1;
}
