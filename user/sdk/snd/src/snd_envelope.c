/* Foreground envelope emitter shared by manual and caller-buffer notes. */
#include "kos.h"
#include "snd_private.h"

/* --- the compiler ------------------------------------------------------ */

/**
 * Foreground-local byte-program writer borrowing one fixed voice buffer. cursor never advances
 * past limit; full latches capacity refusal. run is pending unsigned tick count at last
 * attenuation and is split before overflow; voice is idle until caller installs completed program.
 */
struct snd_compiler {
	uint8_t *buffer;
	uint16_t size;
	uint16_t capacity;
	uint8_t last_atten;
	unsigned int run;       /* ticks at last_atten, not yet emitted */
	unsigned char full;
};

/**
 * @brief Append one byte to the caller-owned compiler buffer if capacity remains; otherwise
 * latch full without advancing cursor. Subsequent emits remain bounded by limit.
 */
static void emit(struct snd_compiler *compiler, uint8_t byte)
{
	if (compiler->size == 65535u) {
		compiler->full = 1u;
		return;
	}
	if (compiler->buffer != (uint8_t *)0) {
		if (compiler->size >= compiler->capacity) compiler->full = 1u;
		else compiler->buffer[compiler->size] = byte;
	}
	++compiler->size;
}

/**
 * @brief Encode a nonzero tick run as WAIT8 or little-endian WAIT16 through emit; zero emits
 * nothing. Capacity failure is latched in compiler rather than returned here.
 */
static void wait(struct snd_compiler *compiler, unsigned int ticks)
{
	if (ticks == 0u) {
		return;
	}
	if (ticks <= 255u) {
		emit(compiler, SND_P_WAIT8);
		emit(compiler, (uint8_t)ticks);
	} else {
		emit(compiler, SND_P_WAIT16);
		emit(compiler, (uint8_t)ticks);
		emit(compiler, (uint8_t)(ticks >> 8));
	}
}

/* One envelope tick at linear `level`: emits WAIT/ATTEN only when the
 * mapped attenuation changes (at most one pair per level change). */
/**
 * @brief Accumulate one envelope tick, emitting the prior wait and a level command only when
 * mapped hardware attenuation changes. The compiler owns the pending run and last_atten; callers
 * bound tick accumulation.
 */
static void step(struct snd_compiler *compiler, uint8_t level)
{
	uint8_t atten = snd_level_table[level];

	if (atten != compiler->last_atten) {
		wait(compiler, compiler->run);
		emit(compiler, SND_P_ATTEN);
		emit(compiler, level);
		compiler->last_atten = atten;
		compiler->run = 0u;
	}
	if (compiler->run == 65535u) {
		wait(compiler, compiler->run);
		compiler->run = 0u;
	}
	++compiler->run;
}

/**
 * @brief Interpolate a linear level from start to end at step_no/steps with unsigned arithmetic.
 * Caller supplies nonzero steps and bounded products; no division or range refusal occurs here.
 */
static uint8_t ramp(uint16_t start, uint16_t end, uint16_t step_no,
		    uint16_t steps)
{
	unsigned int span;
	unsigned int delta;

	if (start >= end) {
		span = (unsigned int)(start - end);
		delta = (span * (unsigned int)step_no) /
			(unsigned int)steps;
		return (uint8_t)(start - delta);
	}
	span = (unsigned int)(end - start);
	delta = (span * (unsigned int)step_no) / (unsigned int)steps;
	return (uint8_t)(start + delta);
}

/* The envelope the sndtest adsr reference reproduces:
 *   attack: 0 -> peak over attack_ticks (0 ticks: peak at once);
 *   decay:  peak -> sustain over decay_ticks;
 *   gate:   held for gate_ticks;
 *   release: sustain -> 0 over release_ticks (0 ticks: silent at once).
 * The final attenuation-15 step always ends the program. */
/**
 * @brief Compile period, attack, decay, gate and release into this voice's fixed program, ending
 * in silence and END. Caller has idled the voice and validated note/instrument. ENOSPC reports
 * truncated program bytes without installing them; run arithmetic is unsigned and can wrap.
 * Implementation walkthrough:
 * 1. Initialize bounded program writer.
 * 2. Emit divisor before envelope phases.
 * 3. Accumulate gate then release; unsigned tick sums is split before overflow.
 * 4. Append final silence and END; report capacity latch without installation.
 */
int snd_compile_note_event(uint8_t *program, uint16_t capacity,
			uint16_t *written, snd_note_t note,
			uint16_t gate_ticks,
			const struct snd_instrument_simple *instrument, uint8_t retain_silence)
{
	const uint16_t *table = snd_custom_table != (const uint16_t *)0 ?
		snd_custom_table : snd_a440_table;
	struct snd_compiler compiler;
	unsigned int i;

	/* Phase 1: Initialize bounded program writer. */
	compiler.buffer = program;
	compiler.capacity = capacity;
	compiler.size = 0u;
	compiler.last_atten = 0xFFu;
	compiler.run = 0u;
	compiler.full = 0u;

	/* Phase 2: Emit divisor before envelope phases. */
	emit(&compiler, SND_P_PERIOD);
	emit(&compiler, (uint8_t)table[note]);
	emit(&compiler, (uint8_t)(table[note] >> 8));
	for (i = 0u; i < instrument->attack_ticks; ++i) {
		step(&compiler, ramp(0u, instrument->peak_level,
				     (uint16_t)(i + 1u),
				     instrument->attack_ticks));
	}
	if (instrument->attack_ticks == 0u) {
		step(&compiler, instrument->peak_level);
	}
	for (i = 0u; i < instrument->decay_ticks; ++i) {
		step(&compiler, ramp(instrument->peak_level,
				     instrument->sustain_level,
				     (uint16_t)(i + 1u),
				     instrument->decay_ticks));
	}
	/* Phase 3: Accumulate gate then release; unsigned tick sums is split before overflow. */
	if (gate_ticks > 65535u - compiler.run) {
		wait(&compiler, compiler.run);
		compiler.run = 0u;
	}
	compiler.run += gate_ticks;
	for (i = 0u; i < instrument->release_ticks; ++i) {
		step(&compiler, ramp(instrument->sustain_level, 0u,
				     (uint16_t)(i + 1u),
				     instrument->release_ticks));
	}
	/* Phase 4: Append final silence and END; report capacity latch without installation. */
	/* A silent envelope tail still occupies its complete event duration.
	 * Ordinary manual traces retain their historical terminal behavior. */
	if (retain_silence && compiler.last_atten == 15u) {
		wait(&compiler, compiler.run);
		compiler.run = 0u;
	}
	step(&compiler, 0u);      /* the guaranteed final silence      */
	emit(&compiler, SND_P_END);
	*written = compiler.size;
	return compiler.full != 0u ? -KOS_ENOSPC : 0;
}

/**
 * @brief Compile a release ramp from the sampled linear level into an idle voice's program.
 * Appends final silence and END; ENOSPC leaves partial program storage, never a newly installed
 * voice.
 * Implementation walkthrough:
 * 1. Initialize writer while voice is idle.
 * 2. Compile release from previously sampled level.
 * 3. Terminate with silence and return capacity status.
 */
int snd_compile_release_program(uint8_t *program, uint16_t capacity,
			   uint16_t *written, uint8_t from_level,
			   uint8_t release_ticks)
{
	struct snd_compiler compiler;
	unsigned int i;

	/* Phase 1: Initialize writer while voice is idle. */
	compiler.buffer = program;
	compiler.capacity = capacity;
	compiler.size = 0u;
	compiler.last_atten = 0xFFu;
	compiler.run = 0u;
	compiler.full = 0u;
	/* Phase 2: Compile release from previously sampled level. */
	for (i = 0u; i < release_ticks; ++i) {
		step(&compiler, ramp(from_level, 0u, (uint16_t)(i + 1u),
				     release_ticks));
	}
	/* Phase 3: Terminate with silence and return capacity status. */
	step(&compiler, 0u);
	emit(&compiler, SND_P_END);
	*written = compiler.size;
	return compiler.full != 0u ? -KOS_ENOSPC : 0;
}


int snd_compile_note_program(uint8_t *buffer, uint16_t capacity,
                            uint16_t *written, snd_note_t note,
                            uint16_t gate_ticks,
                            const struct snd_instrument_simple *instrument)
{
	return snd_compile_note_event(buffer, capacity, written, note, gate_ticks,
				      instrument, 0u);
}
