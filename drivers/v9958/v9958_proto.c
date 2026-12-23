/** Resident VIDEO protocol. Own the hardware lease, frame IRQ, native
 * streams, direct port discovery and checked recovery generation. */
#include "kos/errno.h"
#include "driver.h"
#include "kos/protocol.h"
#include "kos/kvideo.h"

#include "hardware.h"

#include "v9958_driver.h"

/*
 * Staging block in the driver state: native streaming operations copy the caller's buffer into it.
 */
#define V9958_DRIVER_BATCH 64u

/**
 * Driver-owned borrowed fixed bootstrap API pointer, initialized before
 * dispatch/IRQ use and retained for image lifetime.
 */
static const struct driver_api *v9958_driver_api;
/**
 * Driver-owned 64-byte serialized copy staging; contents overwritten each
 * chunk and no pointer escapes dispatch.
 */
static uint8_t v9958_batch[V9958_DRIVER_BATCH];
/**
 * KVIDEO_OP_DIRECT_INFO's record (struct kvideo_direct_info): version,
 * backend, capability flags, 128 KiB VRAM, the five ports, zero reserved
 * bytes.
 */
static const uint8_t v9958_direct_record[sizeof(struct kvideo_direct_info)] = {
	KVIDEO_DIRECT_INFO_VERSION,
	KVIDEO_BACKEND_V9958,
	(uint8_t)(KVIDEO_DIRECT_IO | KVIDEO_HW_WAIT | KVIDEO_PALETTE |
		  KVIDEO_YJK),
	0u, /* the flags' high byte */
	128u,
	0u, /* vram_kib's high byte */
	KOS_V9958_DATA_PORT,
	KOS_V9958_CMD_PORT,
	KOS_V9958_PALETTE_PORT,
	KOS_V9958_INDIRECT_PORT,
	KOS_V9958_CONFIG_PORT
};

/**
 * Copy a constant record to the request's OUT buffer. Return 0 or the copy
 * refusal (no OUT buffer, or one shorter than length).
 */
static int16_t v9958_record_out(const struct kos_request *r,
				const uint8_t *record, uint16_t length)
{
	int16_t copied = kos_copy_out(r->token, 0u, record, length);

	return copied < 0 ? copied : 0;
}

/* --- the vertical-blank event ------------------------------------------
 *
 * The program holding the VDP exclusively may subscribe (SYS_NOTIFY on its
 * handle) to the V9958's frame interrupt.  The interrupt reaches the CPU
 * on /INT (the configuration latch's D0 = 0, which this driver keeps) as
 * the source IRQ_VDP_FF, since the VDP supplies no IM2 vector.  The hold
 * claims the source (an unclaimed one would not be acknowledged, and a
 * holder may enable the interrupt without subscribing); the subscription
 * selects status register 0, and the handler reads it, which clears the
 * frame flag and releases /INT, and posts the event, delivered when the
 * interrupt returns into the program.  The frame interrupt itself (IE0 in
 * R#1) is the program's to enable, as on a ColecoVision: it writes R#1
 * anyway. Even without a subscription the holder must leave S#0
 * selected while IE0 is live and keep the native WAIT path enabled.
 * Release disables IE0 before resetting or preserving and dropping the claim.
 *
 * Reading status resets the command port's two-byte latch: a program's own
 * register writes must not be split by the interrupt (write them from the
 * event handler, or masked), as under a ColecoVision's VDP NMI. */
extern void v9958_io_select_status0(void);
extern void v9958_io_vblank_ack(void);
/**
 * Shared VDP status-selector mode flag owned by low-level I/O/subscription
 * paths. Nonzero means exclusive status 0 acknowledgment mode; release resets
 * it before display reinitialization.
 */
extern uint8_t v9958_status0;

/** Exclusive reset generation. Negative means uncertain cleanup, fail closed. */
static int16_t video_epoch;
/** A yielded bitmap is immutable until another exclusive acquisition. */
static uint8_t preserved;
/** Exclusive hold owns IRQ. Clearing the event id retains status 0 mode. */
static uint8_t v9958_vblank_sub;     /* the subscription id, 0 = none */

/**
 * Masked driver IRQ handler: acknowledge VDP status 0, post subscribed event
 * when nonzero. context ignored; status read clears frame flag and
 * command-port byte latch. Nucleus owns stack/mapping restore and RETI.
 */
void v9958_vblank_irq(void *context)
{
	(void)context;
	v9958_io_vblank_ack();
	if (v9958_vblank_sub != 0u) {
		v9958_driver_api->event_post(v9958_vblank_sub);
	}
}

/**
 * Accept nonzero subscription only during exclusive hold with no existing
 * subscriber, else EBUSY. Select status 0 if needed; sub 0 clears id while
 * keeping hold acknowledgment. No IRQ claim here and no hardware frame-enable
 * change.
 */
static int16_t v9958_vblank_subscribe(uint8_t sub)
{
	if (sub != 0u) {
		if (v9958_state.exclusive == 0u || v9958_vblank_sub != 0u) {
			return (int16_t)-KOS_EBUSY;
		}
		if (v9958_status0 == 0u) {
			v9958_io_select_status0();
		}
	}
	v9958_vblank_sub = sub; /* 0: the hold keeps the acknowledge */
	return 0;
}

/**
 * For a nonempty IN buffer, copy its bytes in 64-byte batches and send native
 * operation E. No buffer EINVAL; first copy failure EINVAL, late copy failure
 * earlier count, native failure EINVAL even after prior writes. The buffer
 * stays stable; port output cannot be rolled back.
 */
static int16_t v9958_driver_stream(struct kos_request *r)
{
	uint8_t operation = (uint8_t)r->de;
	uint16_t length = KOS_REQ_LENGTH(r);
	uint16_t done = 0u;

	/*
	 * The streaming operations' protocol rule, the same one v9958_send() applies:
	 * a zero-length transfer is refused.
	 */
	if (length == 0u) {
		return (int16_t)-KOS_EINVAL;
	}
	while (done < length) {
		uint16_t chunk = (uint16_t)(length - done);

		if (chunk > V9958_DRIVER_BATCH) {
			chunk = V9958_DRIVER_BATCH;
		}
		if (kos_copy_in(r->token, done, v9958_batch, chunk) < 0) {
			return done != 0u ? (int16_t)done
					  : (int16_t)-KOS_EINVAL;
		}
		if (v9958_send(&v9958_state, operation, v9958_batch,
			       chunk) != 0) {
			return (int16_t)-KOS_EINVAL;
		}
		done = (uint16_t)(done + chunk);
	}
	return (int16_t)done;
}

/**
 * Claim the VDP frame interrupt for v9958_vblank_irq (context 0). Its own
 * function so the claim compiles to the one operand form the placement
 * check pins (tools/kernelplace.py driver_code_operands). Returns the
 * executive's status: 0, or nonzero when the source is held.
 */
int8_t v9958_vblank_claim(void)
{
	return v9958_driver_api->irq_claim(KOS_IRQ_VDP_FF,
					   (uint16_t)v9958_vblank_irq, 0u);
}

/**
 * Channel-call handler (the generated shim's body): native streams and exclusive lifecycle. Claim VDP IRQ before publishing hold; release
 * clears hold/sub/status. Only checked quiescent yield preserves pixels.
 * Cleanup failure poisons subsequent acquisitions. Return helper errors/count, EBUSY duplicate/claim
 * refusal, EINVAL unknown operation. No provider unload or rollback of
 * partial VRAM changes.
 *
 * Implementation walkthrough:
 * 1. Select lifecycle and operation path.
 * 2. Check quiescence before dropping the claim. Reset on ordinary close.
 * 3. Submit only the supported native operations.
 */
int16_t v9958_driver_dispatch(struct kos_request *r)
{
	/*
	 * Phase 1 — Select lifecycle and operation path.
	 */
	/* Lifecycle messages are nucleus-only, even on an owned drawing row. */
	if (r->op >= KOS_OP_SUBSCRIBE && r->caller != KOS_IPC_CALLER_PROVIDER)
		return -KOS_EINVAL;
	/* The final ordinary guard is notified by the nucleus. If a drawing
	 * row still exists, its own exclusive release owns reset and IRQ.
	 * With no holder, reclaim only a healthy abandoned preserved gap. */
	if (r->object != 0u && r->object != KVIDEO_DRAW_OBJECT) {
		if (r->object != KVIDEO_GUARD_OBJECT || r->op != KOS_OP_RELEASE || r->de) return -KOS_EINVAL;
		if (video_epoch < 0) return -KOS_EIO;
		if (!v9958_state.exclusive && preserved) {
			if (v9958_display_reset() != 0 || video_epoch == KVIDEO_EPOCH_MAX) {
				video_epoch = -1;
				return -KOS_EIO;
			}
			++video_epoch;
			preserved = 0u;
		}
		return 0;
	}
	/* Only a drawing row can claim the device or register events.
	 * An ordinary last release never owns an IRQ or resets a holder. */
	if (r->object != KVIDEO_DRAW_OBJECT &&
	    (r->op == KOS_OP_ACQUIRE || r->op == KOS_OP_SUBSCRIBE ||
	     r->op == KVIDEO_OP_DIRECT_INFO ||
	     (r->op == KOS_OP_RELEASE && r->de))) return -KOS_EBUSY;
	/* Preserve gaps and drawing leases exclude ordinary mutation. */
	if ((preserved || video_epoch < 0 || v9958_state.exclusive) &&
	    (r->op == KVIDEO_OP_SEND || r->op == KVIDEO_OP_RESET)) return -KOS_EBUSY;
	switch (r->op) {
	case KVIDEO_OP_EPOCH:
		return video_epoch < 0 ? -KOS_EIO : video_epoch;
	case KOS_OP_ACQUIRE:
		if (video_epoch < 0) return -KOS_EIO;
		/*
		 * One object, one exclusive holder: the console's own handles are ordinary
		 * binds, so the request only ever meets another takeover.
		 */
		if (v9958_state.exclusive != 0u) {
			return (int16_t)-KOS_EBUSY;
		}
		if (v9958_vblank_claim() != 0) {
			return (int16_t)-KOS_EBUSY;
		}
		preserved = 0u;
		v9958_state.exclusive = 1u;
		return 0;
	/* Phase 2 — Only the VFS may request preserve. A former subscription
	 * can leave S#0 selected. Reject preserve and reset in that case. */
	case KOS_OP_RELEASE:
		/* The nucleus supplies DE=2 only after retiring a checked row.
		 * A client CALL, even on a live handle, has a process identity. */
		if (r->de != 0u) {
			if (r->de > KVIDEO_RELEASE_YIELD || !v9958_state.exclusive)
				return -KOS_EINVAL;
			int16_t result = 0;
			uint8_t keep = r->de == KVIDEO_RELEASE_YIELD && !v9958_vblank_sub && !v9958_status0;

			/* IE0 may be live even without a subscription. Keep the
			 * native WAIT path available and select S#0 under DI so
			 * io_reg protects both latch writes from IRQ status reads.
			 * Only then can reset safely issue its unmasked pairs. */
			if (!v9958_status0) v9958_io_select_status0();
			v9958_io_reg(keep ? KOS_V9958_R1_DISPLAY_ON : KOS_V9958_R1_DISPLAY_OFF,
				     KOS_V9958_REG_R1);
			v9958_status0 = 0u;
			if (keep) {
				/* The client finished CPU transfers and hid sprites.
				 * With IE0 off the final CE wait can poll S#2 directly. */
				v9958_io_reg(KOS_V9958_R15_STATUS2, KOS_V9958_REG_R15);
				v9958_io_wait_command();
			}
			v9958_state.exclusive = 0u;
			v9958_vblank_sub = 0u;
			preserved = keep;
			if (!keep) {
				result = (int16_t)v9958_display_reset();
				if (video_epoch == KVIDEO_EPOCH_MAX || result != 0) video_epoch = -1;
				else ++video_epoch;
			}
			if (v9958_driver_api->irq_release(KOS_IRQ_VDP_FF) != 0)
				video_epoch = -1;
			if (video_epoch < 0 || (r->de == KVIDEO_RELEASE_YIELD && !keep)) return -KOS_EIO;
		}
		return 0;
	case KOS_OP_SUBSCRIBE:
		return v9958_vblank_subscribe((uint8_t)r->de);
	case KVIDEO_OP_SEND:
		if ((uint8_t)r->de == KVIDEO_PRESENT ||
		    (uint8_t)r->de == KVIDEO_RESET) {
			return (int16_t)v9958_send(&v9958_state, (uint8_t)r->de,
						   (const void *)0, 0u);
		}
		return v9958_driver_stream(r);
	case KVIDEO_OP_RESET:
		return (int16_t)v9958_display_reset();
	case KVIDEO_OP_DIRECT_INFO:
		/*
		 * The checked drawing object also needs a healthy live hold.
		 */
		if (v9958_state.exclusive == 0u) {
			return (int16_t)-KOS_EBUSY;
		}
		return v9958_record_out(r, v9958_direct_record,
					sizeof(v9958_direct_record));
	default:
		return (int16_t)-KOS_EINVAL;
	}
}

/** Keep the provider callbacks after the one-time boot segment retires. */
uint8_t v9958_driver_init(const struct driver_boot *boot)
{
    v9958_driver_api = boot->api;
    return 0u;
}
