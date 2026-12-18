/*
 * KonaOS CONSOLE drivers. One source, two build-selected CONSOLE
 * implementations: console-v9958-hid input HID, output VIDEO (the production
 * build) console-serial input and output SERIAL (-DKOS_CONSOLE_SERIAL=1) The
 * host packer selects the implementation by packing the matching manifest
 * (drivers/console/console-v9958-hid.json or console-serial.json) into the
 * store and by resolving that manifest's required dependencies (the order
 * below). There is no runtime probing and no fallback: the driver forwards
 * each console operation to the endpoint its build selected, and a missing
 * required number fails its init (the loader then fails the boot on the early
 * console, 5.3). The production console also owns a serial rescue path: three
 * 1Bh bytes from the serial line toggle input ownership between HID and SERIAL
 * and arm a tee that mirrors WRITE and PUTC to SERIAL (VIDEO first). The
 * rescue state is three bytes in the driver I/O area, read and written only by
 * the dispatch paths. Every operation is one forwarded call: the whole request
 * goes down the chain - its registers, and its buffer as a forward of the
 * console's own live request (KOS_IPC_BUF_FORWARD: the immediate caller's
 * slot, granted explicitly per call) - so a WRITE moves the whole transfer
 * through the console and its output driver without a staging copy here; the
 * tee is two such calls. The console owns no buffer beyond the one-byte serial
 * staging byte and the INFO record, and no IRQ.
 */

#include "kos/errno.h"
#include "driver.h"
#include "kos/protocol.h"
#include "kos/console_render.h"

/*
 * Manifest dependency order, one entry per build.
 */
#if defined(KOS_CONSOLE_SERIAL)
/*
 * console-serial.json: the SERIAL driver serves both directions.
 */
#define CONSOLE_IN_DEP    0u
#define CONSOLE_OUT_DEP   0u
#define CONSOLE_IN_READ   KSIO_OP_READ
#define CONSOLE_IN_GETC   KSIO_OP_GETC
#define CONSOLE_IN_POLL   KSIO_OP_POLL
#define CONSOLE_OUT_WRITE KSIO_OP_WRITE
#define CONSOLE_OUT_PUTC  KSIO_OP_PUTC
/*
 * The grid the serial console's programs draw: the V9958 console's, so a
 * program looks the same on either.
 */
#define CONSOLE_SERIAL_COLS 85u
#define CONSOLE_SERIAL_ROWS 26u
#else
/*
 * console-v9958-hid.json: HID input, VIDEO output, SERIAL as the rescue path
 * (dependency position 2).
 */
#define CONSOLE_IN_DEP       0u
#define CONSOLE_OUT_DEP      1u
#define CONSOLE_SERIAL_DEP   2u
#define CONSOLE_IN_READ      KHID_OP_READ_TEXT
#define CONSOLE_IN_GETC      KHID_OP_GETC
#define CONSOLE_IN_POLL      KHID_OP_POLL
#define CONSOLE_OUT_WRITE    KVIDEO_OP_WRITE
#define CONSOLE_OUT_PUTC     KVIDEO_OP_PUTC
#define CONSOLE_OUT_RENDER   KVIDEO_OP_RENDER
#define CONSOLE_SERIAL_GETC  KSIO_OP_GETC
#define CONSOLE_SERIAL_WRITE KSIO_OP_WRITE
#define CONSOLE_SERIAL_PUTC  KSIO_OP_PUTC
#endif

/**
 * Driver-owned copied dependency endpoint number from manifest order;0 is
 * unavailable and init validates required entries.
 */
static uint8_t console_in;
/**
 * Driver-owned copied dependency endpoint number from manifest order;0 is
 * unavailable and init validates required entries.
 */
static uint8_t console_out;
#if !defined(KOS_CONSOLE_SERIAL)
/**
 * Driver-owned copied dependency endpoint number from manifest order;0 is
 * unavailable and init validates required entries.
 */
static uint8_t console_serial;

/**
 * Permanent serialized rescue state: HID/SERIAL input owner, tee flag and
 * consecutive ESC count. Reset retains ownership/tee; init relies on driver
 * BSS zeroing.
 */
struct console_rescue {
	uint8_t input_owner; /* 0: HID owns input; 1: SERIAL owns it */
	uint8_t tee_armed;   /* WRITE and PUTC are mirrored to SERIAL */
	uint8_t esc_count;   /* consecutive 1Bh bytes seen on SERIAL */
};
/**
 * Permanent serialized rescue state: HID/SERIAL input owner, tee flag and
 * consecutive ESC count. Reset retains ownership/tee; init relies on driver
 * BSS zeroing.
 */
static struct console_rescue console_rescue;

/**
 * The one-byte serial staging buffer: the drain holds the input byte a call
 * serves here, and READ copies it out of here.
 */
static uint8_t console_serial_byte;
/**
 * Validity flag for one held serial byte; READ clears before copy_out so
 * failure loses the byte. Reset discards held input.
 */
static uint8_t console_serial_ready;
/**
 * KCONSOLE_OP_INFO's staging: VIDEO's record lands here (a direct OUT buffer
 * of the console's own state), the tee withdraws the render flag, and the
 * record is copied to the caller.
 */
static uint8_t console_info_record[KCONSOLE_INFO_SIZE];

#define CONSOLE_ESC         0x1Bu
#define CONSOLE_ESC_TRIGGER 3u
#endif

/*
 * Input already dequeued from the controller sits in the input driver's local
 * ring. The reset drains it so nothing typed for the program that is going
 * away is read by the program that starts; the bound covers the controller's
 * own queue plus the ring, and the first empty answer ends the drain earlier.
 */
#define CONSOLE_RESET_DRAIN 160u

/**
 * Call handle's op with the given registers and buffer (buffer/word as in
 * struct kos_ipc_msg; word 0 = none). Return ENODEV for handle 0 or the
 * provider status; the reply words are not needed by any console operation.
 */
static int16_t console_call(uint8_t handle, uint8_t op, uint16_t de,
			    uint16_t hl, uint16_t buffer, uint16_t word)
{
	struct kos_ipc_msg msg;

	if (handle == 0u) {
		return (int16_t)-KOS_ENODEV;
	}
	msg.op = op;
	msg.object = 0u;
	msg.de = de;
	msg.hl = hl;
	msg.buffer = buffer;
	msg.word = word;
	return kos_ipc_call(handle, &msg);
}

/**
 * Drain selected input with at most 160 GETC calls until first negative
 * status, discarding the bytes. No failure is propagated and no infinite
 * input stream blocks reset.
 */
static void console_flush_input(void)
{
	uint16_t guard = CONSOLE_RESET_DRAIN;

	if (console_in == 0u) {
		return;
	}
	do {
		if (console_call(console_in, CONSOLE_IN_GETC, 0u, 0u, 0u, 0u) <
		    0) {
			break;
		}
	} while (--guard != 0u);
}

/**
 * Forward the whole request to handle as op: the same DE and HL, and the
 * request's buffer (if any) as a forward of the console's own live request -
 * the immediate caller's slot, with its direction and length. Return ENODEV
 * for handle 0 or the provider status.
 */
static int16_t console_forward(uint8_t handle, uint8_t op,
			       const struct kos_request *r)
{
	return console_call(handle, op, r->de, r->hl, r->token,
			    r->word != 0u ? (uint16_t)(r->word |
						       KOS_IPC_BUF_FORWARD)
					  : 0u);
}

#if !defined(KOS_CONSOLE_SERIAL)
/**
 * Drain SERIAL through GETC calls until error, a held byte or end of
 * input; no explicit loop bound. Track consecutive ESC: third toggles input
 * owner/arms tee and is consumed; partial ESC bytes are data while SERIAL owns
 * input. drop discards input while continuing gesture recognition. Existing
 * held byte prevents scanning; non-ESC while HID owns input discarded. No
 * result.
 *
 * Implementation walkthrough:
 * 1. Skip absent/held input before reading serial peer.
 * 2. Consume until error/held byte while tracking three-ESC ownership gesture;
 * no explicit bound.
 * 3. Publish one retained byte only for SERIAL owner and nondrop path.
 */
static void console_scan_serial(uint8_t drop)
{
	int16_t byte;

	/*
	 * Phase 1 — Skip absent/held input before reading serial peer.
	 */
	if (console_serial == 0u || console_serial_ready != 0u) {
		return;
	}
	/*
	 * Phase 2 — Consume until error/held byte while tracking three-ESC ownership
	 * gesture; no explicit bound.
	 */
	for (;;) {
		byte = console_call(console_serial, CONSOLE_SERIAL_GETC, 0u, 0u,
				    0u, 0u);
		if (byte < 0) {
			break;
		}
		if ((uint8_t)byte == CONSOLE_ESC) {
			++console_rescue.esc_count;
			if (console_rescue.esc_count >=
			    CONSOLE_ESC_TRIGGER) {
				/*
				 * The third ESC: toggle input ownership and arm the tee. Arming on
				 * takeover rescues a dark screen in one gesture.
				 */
				console_rescue.esc_count = 0u;
				console_rescue.input_owner ^= 1u;
				console_rescue.tee_armed = 1u;
				continue;
			}
			/*
			 * The partial match's ESC is input, not the gesture.
			 */
		} else {
			/*
			 * Any other byte breaks a partial match.
			 */
			console_rescue.esc_count = 0u;
		}
		/*
		 * Phase 3 — Publish one retained byte only for SERIAL owner and nondrop
		 * path.
		 */
		if (drop == 0u && console_rescue.input_owner != 0u) {
			console_serial_byte = (uint8_t)byte;
			console_serial_ready = 1u;
			break;
		}
	}
}

/**
 * Drain serial rescue scan first, then route HID or serve held SERIAL byte.
 * GETC EAGAIN when absent; READ 0 absent/empty buffer, 1 copied, EINVAL on
 * failed copy. READ clears ready before copy_out so held byte is lost on
 * failure. POLL reports held byte; scan has no explicit iteration bound.
 */
static int16_t console_input_op(struct kos_request *r, uint8_t hid_op)
{
	console_scan_serial(0u);
	if (console_rescue.input_owner == 0u) {
		return console_forward(console_in, hid_op, r);
	}
	switch (hid_op) {
	case KHID_OP_GETC:
		if (console_serial_ready == 0u) {
			return (int16_t)-KOS_EAGAIN;
		}
		console_serial_ready = 0u;
		return (int16_t)console_serial_byte;
	case KHID_OP_READ_TEXT:
		if (console_serial_ready == 0u || KOS_REQ_LENGTH(r) == 0u) {
			return 0;
		}
		console_serial_ready = 0u;
		/*
		 * One byte per call: the byte is inspected for the gesture before delivery,
		 * through the one-byte staging buffer.
		 */
		if (kos_copy_out(r->token, 0u, &console_serial_byte, 1u) < 0) {
			return (int16_t)-KOS_EINVAL;
		}
		return 1;
	default:
		return (int16_t)console_serial_ready;
	}
}

#endif

#if defined(KOS_CONSOLE_SERIAL)
/**
 * The serial build's INFO record: the V9958 console's grid, reverse video, no
 * render stream.
 */
static const uint8_t console_info_record[KCONSOLE_INFO_SIZE] = {
	CONSOLE_SERIAL_COLS, CONSOLE_SERIAL_ROWS, KCONSOLE_ATTR_REVERSE, 0u,
	0u, 0u, 0u, 0u
};
#endif

/**
 * KCONSOLE_OP_INFO: copy the struct kconsole_info record to the caller's OUT
 * buffer. The serial build's record is constant; the production build asks
 * VIDEO (KVIDEO_OP_INFO into the console's own staging) and withdraws the
 * render flag while the tee is armed. Return the VIDEO error, the copy error
 * (a missing or short OUT buffer) or 0.
 */
static int16_t console_info(struct kos_request *r)
{
	int16_t result;

#if !defined(KOS_CONSOLE_SERIAL)
	result = console_call(console_out, KVIDEO_OP_INFO, 0u, 0u,
			      (uint16_t)console_info_record,
			      KOS_IPC_BUF_WORD(KOS_IPC_DIR_OUT,
					       KCONSOLE_INFO_SIZE));
	if (result < 0) {
		return result;
	}
	if (console_rescue.tee_armed != 0u) {
		console_info_record[3] &= (uint8_t)~KCONSOLE_INFO_RENDER;
	}
#endif
	result = kos_copy_out(r->token, 0u, console_info_record,
			      KCONSOLE_INFO_SIZE);
	return result < 0 ? result : 0;
}

/**
 * Channel-call handler (the generated shim's body). Route build-selected
 * peers, each a whole-request forward; production rescue toggles input/tee,
 * VIDEO result wins over ignored SERIAL tee errors. RESET drains input but
 * retains rescue ownership/tee. INFO copies the grid record; serial/tee
 * RENDER returns ENOTSUP; unknown op EINVAL. No IRQ or buffer capture.
 *
 * Implementation walkthrough:
 * 1. Select build protocol; each branch returns its provider result.
 * 2. Drain queued input before output reset, retaining rescue ownership/tee.
 * 3. Answer capabilities and refuse render when output cannot reach both
 * screens.
 */
int16_t console_driver_dispatch(struct kos_request *r)
{
	/*
	 * Phase 1 — Select build protocol; each branch returns its provider result.
	 */
	switch (r->op) {
	case KCONSOLE_OP_WRITE:
#if !defined(KOS_CONSOLE_SERIAL)
		if (console_rescue.tee_armed != 0u) {
			int16_t result;

			/*
			 * VIDEO first; a SERIAL failure does not fail the call.
			 */
			result = console_forward(console_out,
						 CONSOLE_OUT_WRITE, r);
			(void)console_forward(console_serial,
					      CONSOLE_SERIAL_WRITE, r);
			return result;
		}
#endif
		return console_forward(console_out, CONSOLE_OUT_WRITE, r);
	case KCONSOLE_OP_READ:
#if !defined(KOS_CONSOLE_SERIAL)
		return console_input_op(r, KHID_OP_READ_TEXT);
#else
		return console_forward(console_in, CONSOLE_IN_READ, r);
#endif
	case KCONSOLE_OP_GETC:
#if !defined(KOS_CONSOLE_SERIAL)
		return console_input_op(r, KHID_OP_GETC);
#else
		return console_forward(console_in, CONSOLE_IN_GETC, r);
#endif
	case KCONSOLE_OP_POLL:
#if !defined(KOS_CONSOLE_SERIAL)
		return console_input_op(r, KHID_OP_POLL);
#else
		return console_forward(console_in, CONSOLE_IN_POLL, r);
#endif
	case KCONSOLE_OP_PUTC:
#if !defined(KOS_CONSOLE_SERIAL)
		if (console_rescue.tee_armed != 0u) {
			int16_t result;

			result = console_forward(console_out,
						 CONSOLE_OUT_PUTC, r);
			(void)console_forward(console_serial,
					      CONSOLE_SERIAL_PUTC, r);
			return result;
		}
#endif
		return console_forward(console_out, CONSOLE_OUT_PUTC, r);
	/*
	 * Phase 2 — Drain queued input before output reset, retaining rescue
	 * ownership/tee.
	 */
	case KCONSOLE_OP_RESET:
		/*
		 * Input the program that is going away never read must not reach the program
		 * that starts.
		 */
#if !defined(KOS_CONSOLE_SERIAL)
		/*
		 * The serial queue and the held byte are drained too, with the gesture still
		 * detected on the way. While SERIAL owns input the HID queue is left alone:
		 * keyboard bytes typed meanwhile are delivered once ownership returns. The
		 * ownership and the tee survive the reset, so the rescue persists across the
		 * launcher's reset before every boot program.
		 */
		console_serial_ready = 0u;
		console_scan_serial(1u);
		if (console_rescue.input_owner == 0u) {
			console_flush_input();
		}
		return console_forward(console_out, KVIDEO_OP_RESET, r);
#else
		console_flush_input();
		/*
		 * This build has no video dependency and keeps no terminal state of its own:
		 * the attributes, the escape parser and the cursor belong to the video
		 * driver, which is not here.
		 */
		return 0;
#endif
	/*
	 * Phase 3 — Answer capabilities and refuse render when output cannot reach
	 * both screens.
	 */
	case KCONSOLE_OP_INFO:
		return console_info(r);
	case KCONSOLE_OP_RENDER:
#if defined(KOS_CONSOLE_SERIAL)
		return (int16_t)-KOS_ENOTSUP;
#else
		/*
		 * While the tee is armed, refuse the render stream: a client that falls back
		 * to ANSI text reaches both screens, and one that renders reaches the V9958
		 * only.
		 */
		if (console_rescue.tee_armed != 0u) {
			return (int16_t)-KOS_ENOTSUP;
		}
		return console_forward(console_out, CONSOLE_OUT_RENDER, r);
#endif
	default:
		return (int16_t)-KOS_EINVAL;
	}
}

/**
 * Copy manifest dependency bytes into permanent console state;
 * nonnull boot/deps required. Return 1 if any build-required endpoint is 0,
 * else 0. No runtime discovery/fallback or resource rollback.
 */
uint8_t console_driver_init(const struct driver_boot *boot)
{
	console_in = boot->deps[CONSOLE_IN_DEP];
	console_out = boot->deps[CONSOLE_OUT_DEP];
#if !defined(KOS_CONSOLE_SERIAL)
	console_serial = boot->deps[CONSOLE_SERIAL_DEP];
#endif
	if (console_in == 0u || console_out == 0u
#if !defined(KOS_CONSOLE_SERIAL)
	    || console_serial == 0u
#endif
	   ) {
		return 1u;
	}
	return 0u;
}
