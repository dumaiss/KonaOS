/*
 * KonaOS IOC resident driver. The IOC transport as a resident driver image:
 * the command/reply lane (SIO1/B) and the bulk lane (SIO1/A) behind the IOC
 * protocol of abi/kos/protocol.h (class KOS_CLASS_IOC, instance 0, version
 * KOS_PROTOCOL_VERSION). Segments: hot this file: the channel-call handler;
 * ioc.c keeps the transport, the framing, CRC and the READY/DONE admission;
 * ioc_io.asm keeps the port I/O, the timing-critical streaming loops, the RT
 * clock and COMMAND_READ. The whole-link recovery path (`state->recover`) is
 * reachable at run time, so ioc_link_bringup() is hot too - not boot-only.
 * boot ioc_boot.c: the one-time SIO1/B and SIO1/A programming. The driver owns
 * no IRQ: the transport is polled with bounded waits, and the command lane is
 * programmed with interrupts off (WR1). Data movement: the reply frame and the
 * bulk block live in the driver's state. A command's reply returns the reply
 * frame's driver-domain address so a provider client reads it in place; a
 * request's buffer (IY) is copied in or out with the request token, which is
 * how application clients reach the same data. A provider caller without a
 * buffer may name a driver-domain block directly (the direct form).
 */

#include "kos/errno.h"
#include "ioc.h"
#include "driver.h"
#include "kos/protocol.h"

#include "ioc_driver.h"
#include "ioc_proto.h"

/*
 * The staged reply frame: TYPE, STATUS, LENGTH, DATA[26]; a KOS_IOC_PHASES
 * build appends the phase table's address (bytes 29-30), written once at init
 * and never touched by an exchange.
 */
#if KOS_IOC_PHASES
#define IOC_REPLY_BYTES (KIOC_PROTOCOL_FRAME_SIZE + 2u)
#else
#define IOC_REPLY_BYTES KIOC_PROTOCOL_FRAME_SIZE
#endif
static uint8_t ioc_reply_frame[IOC_REPLY_BYTES];
/**
 * The bulk transfer block: one admitted lane transfer, 1..512 bytes; also the
 * staging of a buffered COMMAND's request DATA.
 */
static uint8_t ioc_bulk_buffer[KIOC_BULK_MAX];

/**
 * Runtime address of shared staged IOC reply. Clients may read only until next
 * exchange; initialized after relocation.
 */
uint16_t ioc_reply_address;
/**
 * Snapshot of whether bounded LINK_SYNC bring-up succeeded at init; later
 * recovery state is separate and does not update this byte; KIOC_OP_READY is
 * the console-side composition probe.
 */
static uint8_t ioc_link_ready;

/**
 * Execute one command exchange: request type in the low byte of type_length,
 * DATA length (<= KIOC_PROTOCOL_REQUEST_MAX) in the high byte, DATA at data.
 * Return 0 or a transport error; the reply (type, controller status, length,
 * DATA) is in the staged reply frame until the next exchange.
 */
int16_t ioc_driver_command(uint16_t type_length, const uint8_t *data)
{
	struct ioc_request request;
	uint8_t length = (uint8_t)(type_length >> 8);

	if (length > KIOC_PROTOCOL_REQUEST_MAX) {
		return (int16_t)-KOS_EINVAL;
	}
	request.type = (uint8_t)type_length;
	request.status = 0u;
	request.length = length;
	request.data = data;
	return (int16_t)ioc_command((void *)&ioc_state, &request,
				    (struct kioc_frame *)ioc_reply_address);
}

/*
 * The direct form's range: the driver windows (6000h-DFFFh). A provider caller
 * names its own block there; the block must stay visible under this driver's
 * mapping (the shared driver state). Range validation alone grants no
 * ownership or mapping.
 */
#define IOC_DIRECT_BASE 0x6000u
#define IOC_DIRECT_END  0xE000u

/**
 * Direct-form check: a provider caller (caller >= 80h) with no buffer may name
 * a driver-domain block of length bytes at address, wholly inside 6000h-DFFFh.
 * Return the pointer, or NULL for an application caller, a request with a
 * buffer, or an out-of-range block. No mapping or ownership is granted.
 */
static uint8_t *ioc_direct(const struct kos_request *r, uint16_t address,
			   uint16_t length)
{
	if ((r->caller & KOS_IPC_CALLER_PROVIDER) == 0u ||
	    KOS_REQ_DIR(r) != 0u || address < IOC_DIRECT_BASE ||
	    length > IOC_DIRECT_END ||
	    address > (uint16_t)(IOC_DIRECT_END - length)) {
		return (uint8_t *)0;
	}
	return (uint8_t *)address;
}

/**
 * KIOC_OP_COMMAND: E = type, D = DATA length. The DATA comes from the IN
 * buffer (at least D bytes) or, for a provider caller without a buffer, from
 * the driver-domain block at HL; D = 0 needs neither. Return 0 or an error;
 * on success the reply words carry the reply (see ioc_driver_dispatch).
 */
static int16_t ioc_driver_command_request(struct kos_request *r)
{
	uint8_t length = (uint8_t)(r->de >> 8);
	const uint8_t *data = ioc_bulk_buffer;

	if ((KOS_REQ_DIR(r) & KOS_IPC_DIR_IN) != 0u) {
		if (length > KIOC_PROTOCOL_REQUEST_MAX ||
		    length > KOS_REQ_LENGTH(r) ||
		    kos_copy_in(r->token, 0u, ioc_bulk_buffer, length) < 0) {
			return (int16_t)-KOS_EINVAL;
		}
	} else if (length != 0u) {
		data = ioc_direct(r, r->hl, length);
		if (data == (const uint8_t *)0) {
			return (int16_t)-KOS_EINVAL;
		}
	}
	return ioc_driver_command(r->de, data);
}

/**
 * KIOC_OP_REPLY: copy the staged reply frame from offset DE, as many bytes as
 * the OUT buffer holds (nonempty, inside the 29-byte frame). Return the count
 * or EINVAL/copy error. The reply is overwritten by the next command, so the
 * caller serializes its lifetime.
 */
static int16_t ioc_driver_reply(struct kos_request *r)
{
	uint16_t offset = r->de;
	uint16_t length = KOS_REQ_LENGTH(r);

	if ((KOS_REQ_DIR(r) & KOS_IPC_DIR_OUT) == 0u || length == 0u ||
	    offset > KIOC_PROTOCOL_FRAME_SIZE ||
	    length > (uint16_t)(KIOC_PROTOCOL_FRAME_SIZE - offset)) {
		return (int16_t)-KOS_EINVAL;
	}
	return kos_copy_out(r->token, 0u, ioc_reply_frame + offset, length);
}

/**
 * KIOC_OP_BULK_READ: receive one admitted packet into the bulk block and copy
 * it to the OUT buffer (its length is the packet length), or, in the direct
 * form, straight into HL for DE bytes. Return the length or a transport/copy
 * error. A length above 512 becomes 0, which ioc_bulk_read refuses before any
 * I/O; destinations can hold partial data after a failure.
 */
static int16_t ioc_driver_bulk_read(struct kos_request *r)
{
	uint16_t length;
	uint8_t *dst = ioc_bulk_buffer;
	int result;

	if ((KOS_REQ_DIR(r) & KOS_IPC_DIR_OUT) != 0u) {
		length = KOS_REQ_LENGTH(r);
		if (length > KIOC_BULK_MAX) {
			length = 0u;
		}
	} else {
		length = r->de;
		dst = ioc_direct(r, r->hl, length);
		if (dst == (uint8_t *)0) {
			return (int16_t)-KOS_EINVAL;
		}
	}
	result = ioc_bulk_read((void *)&ioc_state, dst, length);
	if (result != KIOC_OK) {
		return (int16_t)result;
	}
	if (dst == ioc_bulk_buffer &&
	    kos_copy_out(r->token, 0u, ioc_bulk_buffer, length) < 0) {
		return (int16_t)-KOS_EINVAL;
	}
	return (int16_t)length;
}

/**
 * KIOC_OP_BULK_WRITE: copy the IN buffer (at most 512 bytes; its length is the
 * packet length) into the bulk block, or, in the direct form, send DE bytes
 * straight from HL; then stream the admitted write. Return the length or a
 * copy/transport error. Success still requires the matching DONE query for
 * storage completion.
 */
static int16_t ioc_driver_bulk_write(struct kos_request *r)
{
	uint16_t length;
	const uint8_t *src = ioc_bulk_buffer;
	int result;

	if ((KOS_REQ_DIR(r) & KOS_IPC_DIR_IN) != 0u) {
		length = KOS_REQ_LENGTH(r);
		if (length > KIOC_BULK_MAX ||
		    kos_copy_in(r->token, 0u, ioc_bulk_buffer, length) < 0) {
			return (int16_t)-KOS_EINVAL;
		}
	} else {
		length = r->de;
		src = ioc_direct(r, r->hl, length);
		if (src == (const uint8_t *)0) {
			return (int16_t)-KOS_EINVAL;
		}
	}
	result = ioc_bulk_write((void *)&ioc_state, src, length);
	if (result != KIOC_OK) {
		return (int16_t)result;
	}
	return (int16_t)length;
}

/*
 * KIOC_OP_COMMAND_READ: the command, then the bulk receive its READY admitted,
 * in one call - a run's packets back to back when it admitted more than one -
 * in ioc_io.asm. Provider callers only, direct form: HL names the request
 * block (DATA at 0, the capacity word at KIOC_COMMAND_READ_CAPACITY, the
 * buffer word at KIOC_COMMAND_READ_BUFFER), E the type and D the DATA length
 * (0..20). The READY is judged before the first byte lands: ioc_command admits
 * only a status-0, eight-byte READY with a nonzero transfer id from a
 * bulk-arming class, ioc_admitted_read only the MCU-to-Z80 direction, and the
 * assembly adds the capacity, the echoed offset (READY DATA 4-7 against the
 * block's DATA 2-5) and the buffer (inside 6000h-DFFFh). A refused READY leaves
 * the controller mid-phase, so it is abandoned (phase IDLE, and the link
 * recovers before the next command) and the call answers -KOS_EINVAL. Each
 * packet's header and trailer still follow its payload on the wire
 * (ioc_io_run_read).
 */
extern int16_t ioc_driver_command_read(uint16_t type_length,
				       const uint8_t *block, uint16_t destination);
#if defined(__SDCC)
_Static_assert(KIOC_COMMAND_READ_CAPACITY == 20u &&
	       KIOC_COMMAND_READ_BUFFER == 22u && KIOC_OK == 0 &&
	       KOS_EINVAL == 2,
	       "ioc_io.asm IOC_CR_*");
_Static_assert(__builtin_offsetof(struct kos_request, object) == 2u &&
	       __builtin_offsetof(struct kos_request, op) == 3u &&
	       __builtin_offsetof(struct kos_request, de) == 12u &&
	       __builtin_offsetof(struct kos_request, hl) == 14u,
	       "ioc_io.asm ioc_driver_rt request offsets");
#endif

/**
 * Receive an admitted command into the supplied driver destination or a
 * forwarded, single-page OUT extent. Borrow before issuing a command; an
 * unavailable or clipped borrow returns EAGAIN before wire activity.
 *
 * The forwarded form keeps the command block in the shared driver DATA page.
 * The borrowed window replaces only the unused DATA window of the IOC.
 * Restore that entry after the native command/receive path returns, including
 * controller refusal and transport failure.
 */
static int16_t ioc_command_read(struct kos_request *r)
{
	const uint8_t *block;
	uint16_t destination;
	uint16_t length;
	uint16_t lent;
	int16_t result;

	if ((uint8_t)(r->de >> 8) > KIOC_COMMAND_READ_CAPACITY) {
		return (int16_t)-KOS_EINVAL;
	}
	if (KOS_REQ_DIR(r) == 0u) {
		block = ioc_direct(r, r->hl, KIOC_COMMAND_READ_BUFFER + 2u);
		if (block == (const uint8_t *)0) {
			return (int16_t)-KOS_EINVAL;
		}
		destination = (uint16_t)block[KIOC_COMMAND_READ_BUFFER] |
			((uint16_t)block[KIOC_COMMAND_READ_BUFFER + 1u] << 8);
		return ioc_driver_command_read(r->de, block, destination);
	}
	if ((r->caller & KOS_IPC_CALLER_PROVIDER) == 0u ||
	    (r->word & KOS_IPC_BUF_FORWARD) == 0u ||
	    KOS_REQ_DIR(r) != KOS_IPC_DIR_OUT ||
	    r->hl < 0xA000u || r->hl > 0xC000u - (KIOC_COMMAND_READ_BUFFER + 2u)) {
		return (int16_t)-KOS_EINVAL;
	}
	block = (const uint8_t *)r->hl;
	length = (uint16_t)block[KIOC_COMMAND_READ_CAPACITY] |
		((uint16_t)block[KIOC_COMMAND_READ_CAPACITY + 1u] << 8);
	if (length != KOS_REQ_LENGTH(r)) {
		return (int16_t)-KOS_EINVAL;
	}
	destination = (uint16_t)kos_borrow(r->token, 0u, length, KOS_IPC_DIR_OUT, &lent);
	if (destination == 0u) {
		return (int16_t)-KOS_EAGAIN;
	}
	result = lent == length ? ioc_driver_command_read(r->de, block, destination)
		: (int16_t)-KOS_EAGAIN;
	kos_borrow_release();
	return result;
}

/*
 * The RT clock's three operations (KIOC_OP_RT_CLOCK, KOS_OP_ACQUIRE,
 * KOS_OP_RELEASE), in ioc_io.asm; anything else is -KOS_EINVAL.
 */
extern int16_t ioc_driver_rt(struct kos_request *r);

/**
 * Channel-call handler (the generated shim's body). Routes command/reply,
 * bulk, status, readiness and combined read; anything else goes to the RT
 * lifecycle decoder, which refuses unsupported ops. A COMMAND or COMMAND_READ
 * whose exchange succeeded answers reply DE = the staged reply frame's
 * driver-domain address and reply BC = type | status << 8. Transport and
 * controller statuses remain distinct.
 *
 * Implementation walkthrough:
 * 1. Route command/reply and bulk operations to their admission-owning
 * implementations.
 * 2. Keep semantic status/readiness queries separate from wire exchanges.
 * 3. Delegate RT lifecycle and unsupported-op refusal to RT decoder.
 */
int16_t ioc_driver_dispatch(struct kos_request *r)
{
	int16_t result;

	/*
	 * Phase 1 — Route command/reply and bulk operations to their admission-owning
	 * implementations.
	 */
	/* Both IOC publications share this dispatcher. An ordinary raw
	 * command must not replace the mask, consume a claimed mouse, or
	 * bypass the same rule by naming the combined bulk-read operation. */
	if ((r->op == KIOC_OP_COMMAND || r->op == KIOC_OP_COMMAND_READ) &&
	    r->caller < KOS_IPC_CALLER_PROVIDER) {
		if ((uint8_t)r->de == IOC_CMD_HID_SERVICE) return -KOS_EINVAL;
		if ((uint8_t)r->de == IOC_CMD_HID_MOUSE && input_mouse_owner)
			return -KOS_EBUSY;
	}
	switch (r->op) {
	case KIOC_OP_COMMAND:
		result = ioc_driver_command_request(r);
		break;
	case KIOC_OP_COMMAND_READ:
		result = ioc_command_read(r);
		break;
	case KIOC_OP_REPLY:
		return ioc_driver_reply(r);
	case KIOC_OP_BULK_READ:
		return ioc_driver_bulk_read(r);
	case KIOC_OP_BULK_WRITE:
		return ioc_driver_bulk_write(r);
	/*
	 * Phase 2 — Keep semantic status/readiness queries separate from wire
	 * exchanges.
	 */
	case KIOC_OP_STATUS:
		return (int16_t)ioc_status((void *)&ioc_state);
	case KIOC_OP_READY:
		return (int16_t)(ioc_link_ready != 0u ? 1 : 0);
	/*
	 * Phase 3 — Delegate RT lifecycle and unsupported-op refusal to RT decoder.
	 */
	default:
		if (r->op == KIOC_OP_FIRMWARE) {
			/* PING echoes sixteen data bytes before its firmware byte.
			 * Validate the reply in the same serialized exchange. */
			result = ioc_driver_command(1u, ioc_bulk_buffer);
			if (result < 0) return result;
			if (ioc_reply_frame[0] != 0x81u || ioc_reply_frame[1] ||
			    ioc_reply_frame[2] <= 16u) return -KOS_EIO;
			return ioc_reply_frame[3u + 16u];
		}
		return ioc_driver_rt(r);
	}
	r->reply_de = ioc_reply_address;
	r->reply_bc = (uint16_t)ioc_reply_frame[0] |
		      ((uint16_t)ioc_reply_frame[1] << 8);
	return result;
}

/**
 * Initialize the stage address and the optional phase-table address, then
 * attempt bounded LINK_SYNC. Return 0 even when link unavailable; readiness
 * snapshot reflects init probe, not every subsequent recovery. No IRQ claim.
 */
uint8_t ioc_driver_init(const struct driver_boot *boot)
{
	(void)boot;
	ioc_reply_address = (uint16_t)ioc_reply_frame;
#if KOS_IOC_PHASES
	/*
	 * The measurement build's handshake: where this driver's read-path phase
	 * table is, after the reply frame, so the IOC-FAT driver can read the
	 * stamps of the exchange it just ran. Stored as a word at run time: a
	 * byte-fragmented store of a relocatable address is the form the
	 * container packer refuses.
	 */
	*(uint16_t *)(ioc_reply_frame + KIOC_PROTOCOL_FRAME_SIZE) =
		(uint16_t)&ioc_phases;
#endif
	/*
	 * The one bounded LINK_SYNC bring-up, here in the runtime driver domain. A
	 * down link is not a load refusal: the driver initializes, KIOC_OP_READY
	 * reports 0, and the first ordinary operation attempts the whole-link
	 * recovery. A build whose own dependencies need the link fails its boot
	 * through those drivers.
	 */
	ioc_link_ready = (uint8_t)(ioc_link_bringup() == KIOC_OK ? 1u : 0u);
	return 0u;
}
