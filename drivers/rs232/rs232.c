/*
 * KonaOS RS-232 driver: the user serial port, SIO0 channel A, published as
 * /dev/serial/1. It is the worked example of docs/driver-example.md.
 *
 * The port runs at 9600 baud, 8N1. CTC channel 0 supplies its clock. The
 * driver polls and uses no interrupt.
 */

#include "driver.h"
#include "kos/errno.h"
#include "kos/protocol.h"

#include "hardware.h"

static __sfr __at KOS_SIO0A_DATA rs232_data;
static __sfr __at KOS_SIO0A_CTRL rs232_ctrl;
static __sfr __at KOS_CTC0_PORT rs232_clock;

/* 1.8432 MHz / 12 = 153600 Hz, which the SIO divides by 16. */
#define RS232_BAUD    9600u
#define RS232_DIVISOR 12u

/**
 * KSIO_OP_INFO's record: direct I/O for a holder, the two ports and the baud rate,
 * little-endian.
 */
static const uint8_t rs232_info[KSIO_INFO_SIZE] = {
	KSIO_CAP_DIRECT_IO, KOS_SIO0A_DATA, KOS_SIO0A_CTRL,
	(uint8_t)(RS232_BAUD & 0xFFu), (uint8_t)(RS232_BAUD >> 8), 0u, 0u
};

/**
 * The channel after its reset: 8N1 at x16, receiver and transmitter on, RTS
 * and DTR on, interrupts and Wait/Ready off. Pairs of register and value.
 */
static const uint8_t rs232_setup[] = {
	KOS_SIO_WR0_CHANNEL_RESET,
	KOS_SIO_WR_SELECT_WR4, KOS_SIO_WR4_X16_1STOP_NOPARITY,
	KOS_SIO_WR_SELECT_WR3, KOS_SIO_WR3_RX8_NO_AUTO_ENABLES,
	KOS_SIO_WR_SELECT_WR5, KOS_SIO_WR5_TX8_DTR_RTS_ASSERT,
	KOS_SIO_WR_SELECT_WR1, KOS_SIO_WR1_INT_DISABLED
};

/**
 * Start the baud clock and program the channel. Foreground only; the caller
 * owns both devices.
 */
static void rs232_program(void)
{
	uint8_t i;

	rs232_clock = KOS_CTC_CTRL_CONTROL_WORD | KOS_CTC_CTRL_SOFT_RESET |
		      KOS_CTC_CTRL_TIME_CONSTANT | KOS_CTC_CTRL_MODE_COUNTER;
	rs232_clock = RS232_DIVISOR;
	for (i = 0u; i < sizeof(rs232_setup); ++i) {
		rs232_ctrl = rs232_setup[i];
	}
}

/**
 * Send one byte after a bounded wait for the transmitter. Return 0, or
 * -KOS_ETIMEDOUT without sending.
 */
static int16_t rs232_put(uint8_t byte)
{
	uint16_t timeout = KOS_SIO_TX_TIMEOUT;

	while ((rs232_ctrl & KOS_SIO_TX_READY) == 0u) {
		if (--timeout == 0u) {
			return (int16_t)-KOS_ETIMEDOUT;
		}
	}
	rs232_data = byte;
	return 0;
}

/** Return one received byte, or -KOS_EAGAIN when there is none. */
static int16_t rs232_get(void)
{
	if ((rs232_ctrl & KOS_SIO_RR0_RX_AVAILABLE) == 0u) {
		return (int16_t)-KOS_EAGAIN;
	}
	return (int16_t)rs232_data;
}

/** The copy between the caller's buffer and the ports, one piece at a time. */
#define RS232_BATCH 32u
static uint8_t rs232_batch[RS232_BATCH];

/**
 * Send the request's IN buffer. Return the bytes sent, or the error when
 * nothing was sent.
 */
static int16_t rs232_write(struct kos_request *r)
{
	uint16_t length = KOS_REQ_LENGTH(r);
	uint16_t done = 0u;

	while (done < length) {
		uint16_t part = length - done;
		uint8_t i;
		int16_t result;

		if (part > RS232_BATCH) {
			part = RS232_BATCH;
		}
		result = kos_copy_in(r->token, done, rs232_batch, part);
		for (i = 0u; result >= 0 && i < (uint8_t)part; ++i) {
			result = rs232_put(rs232_batch[i]);
			if (result >= 0) {
				++done;
			}
		}
		if (result < 0) {
			return done != 0u ? (int16_t)done : result;
		}
	}
	return (int16_t)done;
}

/**
 * Copy what the receiver holds to the request's OUT buffer. Return the
 * count, 0 when nothing has arrived.
 */
static int16_t rs232_read(struct kos_request *r)
{
	uint16_t length = KOS_REQ_LENGTH(r);
	uint8_t count = 0u;
	int16_t byte;

	while (count < RS232_BATCH && count < length) {
		byte = rs232_get();
		if (byte < 0) {
			break;
		}
		rs232_batch[count++] = (uint8_t)byte;
	}
	return count == 0u ? 0
			   : kos_copy_out(r->token, 0u, rs232_batch, count);
}

/** Answer KSIO_OP_INFO: copy the record to the request's OUT buffer. */
static int16_t rs232_tell(struct kos_request *r)
{
	int16_t result;

	if ((KOS_REQ_DIR(r) & KOS_IPC_DIR_OUT) == 0u ||
	    KOS_REQ_LENGTH(r) < KSIO_INFO_SIZE) {
		return (int16_t)-KOS_EINVAL;
	}
	result = kos_copy_out(r->token, 0u, rs232_info, KSIO_INFO_SIZE);
	return result < 0 ? result : 0;
}

/** The port belongs to the holder of an exclusive channel. */
static uint8_t rs232_held;

/**
 * The operations that begin and end an exclusive hold. Only the nucleus may
 * send them. The end of the hold sets the port up again and empties the
 * receiver, because the holder may have left both in any state.
 */
static int16_t rs232_hold(struct kos_request *r)
{
	uint8_t i;

	if (r->caller != KOS_IPC_CALLER_PROVIDER) {
		return (int16_t)-KOS_EINVAL;
	}
	if (r->op == KOS_OP_ACQUIRE) {
		if (rs232_held != 0u) {
			return (int16_t)-KOS_EBUSY;
		}
		rs232_held = 1u;
		return 0;
	}
	if (r->op == KOS_OP_RELEASE) {
		if (r->de != 0u) {
			rs232_program();
			for (i = 0u; i < 4u; ++i) {
				(void)rs232_get();
			}
			rs232_held = 0u;
		}
		return 0;
	}
	return (int16_t)-KOS_EINVAL;
}

/**
 * Answer a data operation while the port is held, without touching it:
 * output counts as sent, and no input is there.
 */
static int16_t rs232_absent(struct kos_request *r)
{
	if (r->op == KSIO_OP_WRITE) {
		return (int16_t)KOS_REQ_LENGTH(r);
	}
	return r->op == KSIO_OP_GETC ? (int16_t)-KOS_EAGAIN : 0;
}

/** Channel-call handler. Unknown operations and wrong buffers: EINVAL. */
int16_t rs232_dispatch(struct kos_request *r)
{
	uint8_t op = r->op;

	if (op >= KOS_OP_SUBSCRIBE) {
		return rs232_hold(r);
	}
	if (rs232_held != 0u && op <= KSIO_OP_READ) {
		return rs232_absent(r);
	}
	if (op == KSIO_OP_PUTC) {
		return rs232_put((uint8_t)r->de);
	}
	if (op == KSIO_OP_WRITE && (KOS_REQ_DIR(r) & KOS_IPC_DIR_IN) != 0u) {
		return rs232_write(r);
	}
	if (op == KSIO_OP_POLL) {
		return (rs232_ctrl & KOS_SIO_RR0_RX_AVAILABLE) != 0u;
	}
	if (op == KSIO_OP_GETC) {
		return rs232_get();
	}
	if (op == KSIO_OP_READ && (KOS_REQ_DIR(r) & KOS_IPC_DIR_OUT) != 0u) {
		return rs232_read(r);
	}
	if (op == KSIO_OP_INFO) {
		return rs232_tell(r);
	}
	return (int16_t)-KOS_EINVAL;
}

/** Set up the hardware once at boot. Return 0: the driver cannot fail. */
uint8_t rs232_init(const struct driver_boot *boot)
{
	(void)boot;
	rs232_program();
	return 0u;
}
