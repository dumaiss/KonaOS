/* KonaOS libsnd: manual notes and instruments (user/sdk/snd).
 *
 * The C compiler half: every snd_note_on / snd_note_for / snd_note_off
 * call compiles the note and its instrument's envelope into the voice's
 * program buffer - a byte program the assembly engine steps - and hands
 * it over atomically.  No interpretation happens on the tick; equal attenuation runs compress;
 * the fixed86-byte compiler detects overflow across envelope phases.
 *
 * Levels are linear loudness 0..255 and map to the SN76489 attenuation
 * through snd_level_table (255 loudest -> attenuation 0).  The engine
 * keeps each voice's current level, which is what a release starts
 * from.
 */

#include "kos.h"

#include "snd_private.h"

/**
 * Foreground registry of eight copied instrument records and definition flags. Definitions can
 * outlive sessions; snd_voice_init does not clear this registry. Note compiler reads only
 * entries whose flag is set.
 */
struct snd_instrument_simple snd_instruments[SND_INSTRUMENTS];
/**
 * Foreground registry of eight copied instrument records and definition flags. Definitions can
 * outlive sessions; snd_voice_init does not clear this registry. Note compiler reads only
 * entries whose flag is set.
 */
uint8_t snd_instrument_defined[SND_INSTRUMENTS];
/**
 * Library-owned sixteen86-byte byte-program buffers, shared C compiler/ASM engine layout. Clear
 * voice before rewriting; publish complete cursor/active descriptor afterward. No source reads
 * or compilation occur inside tick.
 */
uint8_t snd_programs[SND_VOICE_COUNT][SND_PROGRAM_BYTES];
/**
 * Per-voice session/compiler state: active mirrors installed voice, releasing prevents repeated
 * note_off, instrument identifies copied release settings. Foreground validates index and
 * serializes setup with engine; these arrays are not comprehensively cleared by descriptor
 * initialization.
 */
uint8_t snd_voice_active[SND_VOICE_COUNT];
/**
 * Per-voice session/compiler state: active mirrors installed voice, releasing prevents repeated
 * note_off, instrument identifies copied release settings. Foreground validates index and
 * serializes setup with engine; these arrays are not comprehensively cleared by descriptor
 * initialization.
 */
uint8_t snd_releasing[SND_VOICE_COUNT];
/**
 * Per-voice session/compiler state: active mirrors installed voice, releasing prevents repeated
 * note_off, instrument identifies copied release settings. Foreground validates index and
 * serializes setup with engine; these arrays are not comprehensively cleared by descriptor
 * initialization.
 */
uint8_t snd_voice_instrument[SND_VOICE_COUNT];
/* Nonzero only while an external phrase descriptor is active. */
uint8_t snd_phrase_owned[SND_VOICE_COUNT];

/* --- the manual API ---------------------------------------------------- */

/**
 * @brief Validate an open tone voice, its reservation and tone-2/noise-rate-3 coupling. Return
 * ENODEV, EINVAL or EBUSY without changing state; this helper does not validate note/instrument.
 */
int snd_tone_voice_usable(snd_voice_t voice)
{
	uint8_t chip;

	if (snd_handle == 0) {
		return -KOS_ENODEV;
	}
	if (voice >= SND_VOICE_COUNT || (voice & 3u) == 3u) {
		return -KOS_EINVAL;
	}
	if (snd_phrase_owned[voice] != 0u ||
	    (snd_reserved_voices & (uint16_t)(1u << voice)) != 0u) {
		return -KOS_EBUSY;
	}
	/* Noise rate 3 couples the chip's tone 2: a tone-2 note while
	 * that noise is configured is refused (and the reverse). */
	if ((voice & 3u) == 2u) {
		chip = voice >> 2;
		if ((snd_desired_noise[chip] & 3u) == 3u) {
			return -KOS_EBUSY;
		}
	}
	return 0;
}

/**
 * @brief Copy instrument into registry id 0..7 after kind/noise/sustain validation. EINVAL
 * rejects null, bad id or invalid fields; no session is required. Later mutation of caller
 * storage has no effect.
 */
int snd_define_instrument(uint8_t id,
			  const struct snd_instrument_simple *instrument)
{
	if (id >= SND_INSTRUMENTS || instrument ==
	    (const struct snd_instrument_simple *)0) {
		return -KOS_EINVAL;
	}
	if ((instrument->kind != SND_INSTR_TONE &&
	     instrument->kind != SND_INSTR_NOISE) ||
	    instrument->noise_rate > 3u ||
	    instrument->noise_mode > SND_NOISE_WHITE ||
	    instrument->sustain_level > instrument->peak_level) {
		return -KOS_EINVAL;
	}
	snd_instruments[id] = *instrument;
	snd_instrument_defined[id] = 1u;
	return 0;
}

/**
 * @brief Validate tone voice, note and defined tone instrument; idle the voice before rewriting
 * its program and publish only after successful compilation. Compiler failure leaves the old
 * voice cleared and partial program bytes, with no rollback to its former note.
 * Implementation walkthrough:
 * 1. Validate voice and copied instrument before modifying voice.
 * 2. Idle before overwriting program bytes.
 * 3. Publish metadata/install only after complete compile; failed compile leaves silence.
 */
static int note_start(snd_voice_t voice, snd_note_t note,
		      uint16_t gate_ticks, uint8_t instrument)
{
	const struct snd_instrument_simple *definition;
	int result;
	uint16_t bytes;

	/* Phase 1: Validate voice and copied instrument before modifying voice. */
	result = snd_tone_voice_usable(voice);
	if (result < 0) {
		return result;
	}
	if (note >= SND_NOTE_COUNT || instrument >= SND_INSTRUMENTS ||
	    snd_instrument_defined[instrument] == 0u) {
		return -KOS_EINVAL;
	}
	definition = &snd_instruments[instrument];
	if (definition->kind != SND_INSTR_TONE) {
		return -KOS_EINVAL;
	}
	/* Idle the voice during the compile so the engine never reads a
	 * half-written program. */
	/* Phase 2: Idle before overwriting program bytes. */
	snd_voice_clear(voice);
	result = snd_compile_note_program(snd_programs[voice], SND_PROGRAM_BYTES,
				  &bytes, note, gate_ticks, definition);
	if (result < 0) {
		return result;
	}
	/* Phase 3: Publish metadata/install only after complete compile; failed compile leaves silence. */
	snd_releasing[voice] = 0u;
	snd_voice_instrument[voice] = instrument;
	snd_voice_install(voice);
	return 0;
}

/**
 * @brief Start a tone note using the copied instrument's gate_ticks; reject undefined/out-of-
 * range instrument before voice admission. Other results and partial effects follow note_start.
 */
int snd_note_on(snd_voice_t voice, snd_note_t note, uint8_t instrument)
{
	if (instrument >= SND_INSTRUMENTS ||
	    snd_instrument_defined[instrument] == 0u) {
		return -KOS_EINVAL;
	}
	return note_start(voice, note, snd_instruments[instrument].gate_ticks,
			  instrument);
}

/**
 * @brief Start a tone note with the explicit unsigned gate duration; admission and failure state
 * follow note_start. Zero gate is accepted.
 */
int snd_note_for(snd_voice_t voice, snd_note_t note,
		 uint16_t duration_ticks, uint8_t instrument)
{
	return note_start(voice, note, duration_ticks, instrument);
}

/**
 * @brief Sample the current level, clear the active nonreleasing tone voice, compile its
 * instrument release, then install. Invalid voice/state returns admission error or EINVAL;
 * compilation failure leaves the voice idle rather than restoring its old program.
 * Implementation walkthrough:
 * 1. Validate active nonreleasing voice.
 * 2. Sample old level before idling/compiler writes.
 * 3. Publish release state only after successful compile.
 */
int snd_note_off(snd_voice_t voice)
{
	uint8_t level;
	uint8_t instrument;
	int result;
	uint16_t bytes;

	/* Phase 1: Validate active nonreleasing voice. */
	result = snd_tone_voice_usable(voice);
	if (result < 0) {
		return result;
	}
	if (snd_voice_active[voice] == 0u || snd_releasing[voice] != 0u) {
		return -KOS_EINVAL;
	}
	/* Phase 2: Sample old level before idling/compiler writes. */
	level = snd_voice_level(voice);
	instrument = snd_voice_instrument[voice];
	/* Idle the voice during the compile, exactly as note_start does;
	 * the level was read first. */
	snd_voice_clear(voice);
	result = snd_compile_release_program(snd_programs[voice], SND_PROGRAM_BYTES,
				 &bytes, level, snd_instruments[instrument].release_ticks);
	if (result < 0) {
		return result;
	}
	/* Phase 3: Publish release state only after successful compile. */
	snd_releasing[voice] = 1u;
	snd_voice_install(voice);
	return 0;
}

/**
 * @brief Clear one voice and its release flag after index/session checks. EINVAL rejects index,
 * ENODEV rejects no session; reservations are not checked. Hardware silence is consumed by the
 * engine/flush path.
 */
int snd_voice_silence(snd_voice_t voice)
{
	if (voice >= SND_VOICE_COUNT) {
		return -KOS_EINVAL;
	}
	if (snd_handle == 0) {
		return -KOS_ENODEV;
	}
	snd_releasing[voice] = 0u;
	snd_voice_clear(voice);
	return 0;
}

/**
 * @brief Apply noise mode/rate to a noise voice after session, index, reservation and tone-2
 * coupling checks. Return ENODEV, EINVAL or EBUSY; rate 3 refuses an active or reserved paired
 * tone-2 voice.
 */
int snd_set_noise(snd_voice_t noise_voice, uint8_t mode, uint8_t rate)
{
	uint8_t chip;
	uint8_t tone2;

	if (snd_handle == 0) {
		return -KOS_ENODEV;
	}
	if ((noise_voice & 3u) != 3u || noise_voice >= SND_VOICE_COUNT ||
	    mode > SND_NOISE_WHITE || rate > 3u) {
		return -KOS_EINVAL;
	}
	if ((snd_reserved_voices & (uint16_t)(1u << noise_voice)) != 0u) {
		return -KOS_EBUSY;
	}
	chip = noise_voice >> 2;
	tone2 = (uint8_t)(chip << 2) + 2u;
	if (rate == 3u &&
	    (snd_voice_active[tone2] != 0u ||
	     (snd_reserved_voices & (uint16_t)(1u << tone2)) != 0u)) {
		return -KOS_EBUSY;
	}
	snd_noise_apply(noise_voice, (uint8_t)((rate & 3u) |
					       (mode != 0u ? 4u : 0u)));
	return 0;
}
