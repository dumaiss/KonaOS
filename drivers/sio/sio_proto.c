/*
 * KonaOS SIO0/B resident driver. The SIO driver as a resident driver image:
 * the SIO0/B channel (115200 8N1, the same physical channel as the early
 * console) behind the serial protocol of abi/kos/protocol.h (class
 * KOS_CLASS_SERIAL, instance 0, version KOS_PROTOCOL_VERSION). Segments: hot
 * this file: the protocol dispatch and the bounded operation bodies; the
 * driver's raw port I/O helpers (sio_io.asm) and private state; boot
 * sio_boot.c: the one 115200 8N1 programming sequence, which runs once through
 * the boot-domain entry and is never needed again (the channel reset leaves
 * the receiver enabled and the transmitter idle, so ordinary operations never
 * reprogram the channel). The driver owns no IRQ: the SIO interrupt mode stays
 * disabled (WR1 = 00h), exactly as the early console leaves it. The exclusive
 * hold (KOS_OP_ACQUIRE; the manifest declares the release notification) gives
 * a program the ports KSIO_OP_INFO lists. While it lasts the driver touches no
 * SIO0/B register for any caller - the console's rescue scan and tee included:
 * GETC answers -KOS_EAGAIN, POLL and READ 0, and PUTC and WRITE are counted in
 * `dropped` and answer as if sent, as the V9958 driver does for a held
 * display. The hold's end (KOS_OP_RELEASE, DE != 0) rewrites the setup and
 * drains the FIFO. Data movement: WRITE copies the caller's IN buffer into
 * this driver's staging block in bounded chunks; READ drains the receiver into
 * the same block and copies it to the OUT buffer. Both are token copies - the
 * driver never names a caller address.
 */

#include "kos/errno.h"
#include "driver.h"
#include "kos/protocol.h"

#include "hardware.h"

#include "sio.h"

/* Bounded staging block for the copies to and from the caller's buffer. */
#define SIO_DRIVER_BATCH 64u

/**
 * Driver-owned 64-byte serialized copy staging; contents overwritten each
 * chunk and no pointer escapes dispatch.
 */
static uint8_t sio_batch[SIO_DRIVER_BATCH];

/** Shared rescue word retained across port takeover. Only the foreground
 * client interprets bytes and commits scanner state. */
static uint16_t rescue;

/**
 * KSIO_OP_INFO's record: the direct-I/O flag, the data and control ports, and
 * the baud rate little-endian.
 */
static const uint8_t sio_info[KSIO_INFO_SIZE] = {
	KSIO_CAP_DIRECT_IO,
	KOS_SIO0B_DATA,
	KOS_SIO0B_CTRL,
	(uint8_t)(KOS_SIO0B_BAUD & 0xFFu),
	(uint8_t)((KOS_SIO0B_BAUD >> 8) & 0xFFu),
	(uint8_t)((KOS_SIO0B_BAUD >> 16) & 0xFFu),
	(uint8_t)((KOS_SIO0B_BAUD >> 24) & 0xFFu)
};

/**
 * Copy the request's IN buffer in 64-byte chunks, then send it serially.
 * Return completed chunks on late copy/timeout failure, otherwise first error
 * or the buffer length. A partly sent failing chunk is not included in done;
 * external bytes cannot be rolled back.
 */
static int16_t sio_write_buffer(struct kos_request *r, uint16_t length)
{
	uint16_t done = 0u;

	while (done < length) {
		uint16_t chunk = (uint16_t)(length - done);
		int16_t result;

		if (chunk > SIO_DRIVER_BATCH) {
			chunk = SIO_DRIVER_BATCH;
		}
		result = kos_copy_in(r->token, done, sio_batch, chunk);
		if (result < 0) {
			return done != 0u ? (int16_t)done : result;
		}
		if (sio0b_write(&sio0b_state, (const char *)sio_batch,
				chunk) != (int)chunk) {
			return done != 0u ? (int16_t)done
					  : (int16_t)-KOS_ETIMEDOUT;
		}
		done = (uint16_t)(done + chunk);
	}
	return (int16_t)done;
}

/**
 * Drain up to the OUT buffer's length of currently available bytes into
 * 64-byte staging and copy each chunk out. Return count, 0 empty/zero
 * request, or EINVAL on copy failure. Already consumed input and prior
 * destination writes remain.
 */
static int16_t sio_read_buffer(struct kos_request *r, uint16_t length)
{
	uint16_t done = 0u;

	while (done < length) {
		uint16_t chunk = 0u;

		while (chunk < SIO_DRIVER_BATCH && done < length) {
			int ch = sio0b_getc(&sio0b_state);

			if (ch < 0) {
				break;
			}
			sio_batch[chunk] = (uint8_t)ch;
			++chunk;
			++done;
		}
		if (chunk == 0u) {
			break;
		}
		if (kos_copy_out(r->token, (uint16_t)(done - chunk), sio_batch,
				 chunk) < 0) {
			return (int16_t)-KOS_EINVAL;
		}
	}
	return (int16_t)done;
}

/**
 * Saturating-add amount to latest exclusive hold dropped-byte counter; no port
 * access or caller result.
 */
static void sio_drop(uint16_t amount)
{
	uint16_t total = (uint16_t)(sio0b_state.dropped + amount);

	if (total < amount) {
		total = 0xFFFFu;
	}
	sio0b_state.dropped = total;
}

/**
 * Route validated ordinary serial op to polled leaf/buffer operation. WRITE
 * needs an IN buffer and READ an OUT buffer (EINVAL otherwise); unknown
 * values fall to READ, as only the dispatcher calls with op<=KSIO_OP_READ. No
 * lifecycle ownership change.
 */
static int16_t sio_serve(struct kos_request *r, uint16_t length)
{
	switch (r->op) {
	case KSIO_OP_PUTC:
		return (int16_t)sio0b_putc(&sio0b_state, (char)r->de);
	case KSIO_OP_WRITE:
		if ((KOS_REQ_DIR(r) & KOS_IPC_DIR_IN) == 0u) {
			return (int16_t)-KOS_EINVAL;
		}
		return sio_write_buffer(r, length);
	case KSIO_OP_POLL:
		return (int16_t)sio0b_poll(&sio0b_state);
	case KSIO_OP_GETC:
		return (int16_t)sio0b_getc(&sio0b_state);
	default:
		if ((KOS_REQ_DIR(r) & KOS_IPC_DIR_OUT) == 0u) {
			return (int16_t)-KOS_EINVAL;
		}
		return sio_read_buffer(r, length);
	}
}

/**
 * Channel-call handler (the generated shim's body). During exclusive hold no
 * ordinary data op touches ports: count dropped output, GETC EAGAIN,
 * POLL/READ 0. INFO copies ports/baud to an OUT buffer of at least
 * KSIO_INFO_SIZE; acquire returns EBUSY or owns hold; exclusive release
 * (DE != 0) restores channel/drains FIFO. Unknown op EINVAL; ordinary release
 * is a no-op.
 */
int16_t sio_driver_dispatch(struct kos_request *r)
{
	uint8_t op = r->op;
	uint16_t length = KOS_REQ_LENGTH(r);

	if (op >= KOS_OP_SUBSCRIBE && r->caller != KOS_IPC_CALLER_PROVIDER)
		return -KOS_EINVAL;
	if (op == KSIO_OP_RESCUE_GET) return (int16_t)rescue;
	if (op == KSIO_OP_RESCUE_SET) {
		if (r->de > KSIO_RESCUE_MASK ||
		    (r->de & KSIO_RESCUE_PREFIX) == KSIO_RESCUE_PREFIX)
			return -KOS_EINVAL;
		rescue = r->de;
		return 0;
	}
	if (op <= KSIO_OP_READ) {
		if (sio0b_state.exclusive == 0u) {
			return sio_serve(r, length);
		}
		/*
		 * Held: no port is touched. Nothing is pending for POLL and READ.
		 */
		if (op == KSIO_OP_GETC) {
			return (int16_t)-KOS_EAGAIN;
		}
		if (op == KSIO_OP_PUTC) {
			sio_drop(1u);
		} else if (op == KSIO_OP_WRITE) {
			sio_drop(length);
			return (int16_t)length;
		}
		return 0;
	}
	if (op == KSIO_OP_INFO) {
		int16_t copied;

		if ((KOS_REQ_DIR(r) & KOS_IPC_DIR_OUT) == 0u ||
		    length < KSIO_INFO_SIZE) {
			return (int16_t)-KOS_EINVAL;
		}
		copied = kos_copy_out(r->token, 0u, sio_info, KSIO_INFO_SIZE);
		return copied < 0 ? copied : 0;
	}
	if (op == KOS_OP_ACQUIRE) {
		/*
		 * One port, one holder.
		 */
		if (sio0b_state.exclusive != 0u) {
			return (int16_t)-KOS_EBUSY;
		}
		sio0b_state.exclusive = 1u;
		sio0b_state.dropped = 0u;
		return 0;
	}
	if (op == KOS_OP_RELEASE) {
		/*
		 * Only the hold's end restores the channel; an ordinary handle going away
		 * changes nothing the driver owns.
		 */
		if (r->de != 0u) {
			sio0b_state.exclusive = 0u;
			sio0b_restore();
		}
		return 0;
	}
	return (int16_t)-KOS_EINVAL;
}

/**
 * Nothing to set up at runtime; return 0. Hardware setup belongs to the boot
 * segment; no IRQ or allocation.
 */
uint8_t sio_driver_init(const struct driver_boot *boot)
{
	(void)boot;
	input_serial_hold = &sio0b_state.exclusive;
	input_serial_rescue = &rescue;
	return 0u;
}
