/*
 * KonaOS SOUND resident driver (drivers/sound/). The Afternoon Blend card
 * behind the SOUND protocol of abi/kos/ksound.h (class KOS_CLASS_SOUND,
 * instance 0, version KOS_PROTOCOL_VERSION), published as `/dev/sound`: four
 * SN76489 PSGs at E0h-E3h and a DAC at E4h. The driver is lifecycle plus a
 * coarse path. It owns the card's reset and a batched write, and keeps no copy
 * of the chips' registers: a program holding the device exclusively may write
 * them directly, so every reset has to recover from any register state.
 * KSOUND_OP_INFO the card description into an OUT buffer; KSOUND_OP_WRITE
 * {target, value} pairs from an IN buffer through a 64-byte DRIVER_IO batch,
 * validated in full before the first OUT; KSOUND_OP_RESET the reset routine.
 * KOS_OP_ACQUIRE takes the exclusive hold (a second one is -KOS_EBUSY) and
 * resets the card; KOS_OP_RELEASE with DE != 0 ends a hold and resets it. WRITE and RESET are
 * served on any handle. sound_io.asm owns every port access: the reset and the
 * write loop. The image links no multiply or divide runtime.
 */

#include "kos/errno.h"
#include "kos/ipc.h"
#include "kos/protocol.h"

#include "driver.h"
#include "hardware.h"

extern void sound_io_reset(void);
extern int16_t sound_io_write_sequence(uint16_t token, uint16_t length);

/**
 * Driver-owned single exclusive-hold flag; acquire resets before set,
 * exclusive release clears/resets. Ordinary write/reset remain served.
 */
static uint8_t sound_exclusive;

/**
 * KSOUND_OP_INFO's 24-byte record (struct ksound_info): version, the three
 * capabilities, four PSGs at E0h-E3h, the DAC at E4h, the 3,579,545 Hz PSG
 * clock little-endian, and zero reserved bytes.
 */
static const uint8_t sound_info_record[sizeof(struct ksound_info)] = {
	KSOUND_INFO_VERSION,
	(uint8_t)(KSOUND_CAP_DIRECT_IO | KSOUND_CAP_BATCH_WRITE |
		  KSOUND_CAP_DAC),
	KOS_SOUND_PSG_COUNT,
	KOS_SOUND_DAC_PORT,
	KOS_SOUND_PSG0_PORT,
	KOS_SOUND_PSG1_PORT,
	KOS_SOUND_PSG2_PORT,
	KOS_SOUND_PSG3_PORT,
	(uint8_t)(KOS_SOUND_PSG_CLOCK_HZ & 0xFFu),
	(uint8_t)((KOS_SOUND_PSG_CLOCK_HZ >> 8) & 0xFFu),
	(uint8_t)((KOS_SOUND_PSG_CLOCK_HZ >> 16) & 0xFFu),
	(uint8_t)((KOS_SOUND_PSG_CLOCK_HZ >> 24) & 0xFFu),
	0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u
};

/**
 * Channel-call handler (the generated shim's body). INFO copies the 24-byte
 * record to an OUT buffer of at least that size; WRITE streams the IN
 * buffer's {target, value} pairs (nonzero even length), validated in full
 * before the first OUT; RESET silences the card. ACQUIRE is EBUSY while held,
 * otherwise resets before publishing the hold; RELEASE with DE != 0 (an
 * exclusive end) clears the hold and resets. Anything else is EINVAL.
 * Ordinary WRITE/RESET are served while held; no per-caller identity check.
 */
int16_t sound_driver_dispatch(struct kos_request *r)
{
	uint16_t length = KOS_REQ_LENGTH(r);

	switch (r->op) {
	case KSOUND_OP_INFO:
		if ((KOS_REQ_DIR(r) & KOS_IPC_DIR_OUT) == 0u ||
		    length < sizeof(sound_info_record)) {
			return (int16_t)-KOS_EINVAL;
		}
		length = kos_copy_out(r->token, 0u, sound_info_record,
				      sizeof(sound_info_record));
		return (int16_t)length < 0 ? (int16_t)length : 0;
	case KSOUND_OP_WRITE:
		if ((KOS_REQ_DIR(r) & KOS_IPC_DIR_IN) == 0u || length == 0u ||
		    (length & 1u) != 0u) {
			return (int16_t)-KOS_EINVAL;
		}
		return sound_io_write_sequence(r->token, length);
	case KSOUND_OP_RESET:
		sound_io_reset();
		return 0;
	case KOS_OP_ACQUIRE:
		/*
		 * One object, one exclusive holder. The new holder starts from silence: the
		 * program may write the ports directly.
		 */
		if (sound_exclusive != 0u) {
			return (int16_t)-KOS_EBUSY;
		}
		sound_io_reset();
		sound_exclusive = 1u;
		return 0;
	case KOS_OP_RELEASE:
		/*
		 * Only the exclusive hold's end resets the card; an ordinary handle going
		 * away changes nothing the driver owns.
		 */
		if (r->de != 0u) {
			sound_exclusive = 0u;
			sound_io_reset();
		}
		return 0;
	default:
		return (int16_t)-KOS_EINVAL;
	}
}

/**
 * Reset all PSGs/DAC and return 0. Caller holds serialized boot/device
 * ownership; no IRQ claim or allocation.
 */
uint8_t sound_driver_init(const struct driver_boot *boot)
{
	(void)boot;
	sound_io_reset();
	return 0u;
}
