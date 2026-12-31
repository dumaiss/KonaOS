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
 * KSIO_OP_INFO's record: no direct I/O, the two ports and the baud rate,
 * little-endian.
 */
static const uint8_t rs232_info[KSIO_INFO_SIZE] = {
	0u, KOS_SIO0A_DATA, KOS_SIO0A_CTRL,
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

/** Channel-call handler. Unknown operations and wrong buffers: EINVAL. */
int16_t rs232_dispatch(struct kos_request *r)
{
	if (r->op == KSIO_OP_PUTC) {
		return rs232_put((uint8_t)r->de);
	}
	if (r->op == KSIO_OP_INFO) {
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
