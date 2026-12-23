/*
 * KonaOS TIMER resident driver. The monotonic clock as a resident driver
 * image: CTC channel 2 behind the timer protocol of abi/kos/protocol.h (class
 * KOS_CLASS_TIMER, instance 0, version KOS_PROTOCOL_VERSION), published as
 * /dev/timer. Segments: hot this file and timer.c: the protocol dispatch, the
 * init entry and the tick handler; the driver owns the interrupt source, the
 * nucleus the vectoring (the claim runs here, in the runtime driver domain
 * where the bootstrap interface is visible); boot timer_boot.c: the one-time
 * channel programming, which runs through the boot-domain entry and is never
 * needed again. The handler is C ("abi": "c", drivers/include/driver.h): NOW
 * replies the count in DE/BC, INFO copies the clock constants to the
 * request's OUT buffer, EVENT takes the period in DE/HL. A failed claim would
 * leave the clock dead, so the init refuses the image.
 */

#include "kos/errno.h"
#include "driver.h"
#include "kos/protocol.h"

extern uint32_t timer_counts_now(void);
extern void timer_irq_handler(void *context);
extern void timer_event_irq_handler(void *context);
extern int timer_event_arm(uint32_t period);
extern uint8_t timer_event_subscribed(void);
extern void timer_event_subscribe(uint8_t sub);
extern void timer_event_release(void);

/**
 * Driver-owned borrowed fixed bootstrap API pointer, initialized before
 * dispatch/IRQ use and retained for image lifetime.
 */
const struct driver_api *timer_driver_api;

/**
 * The INFO reply (KTIMER_INFO_SIZE bytes): counts per 10 s, then counts per
 * tick, both little-endian u32.
 */
static const uint32_t timer_info[2] = {
	KOS_TIMER_COUNTS_PER_10S, KOS_TIMER_COUNTS_PER_TICK
};

/**
 * Serve NOW (reply DE/BC = the count, low word first), INFO (the clock
 * constants to the OUT buffer), EVENT (period = DE | HL << 16) and the
 * single subscription lifecycle. Duplicate subscription EBUSY; acquire
 * ENOTSUP; unknown operation or an INFO buffer that is not OUT and at least
 * KTIMER_INFO_SIZE bytes EINVAL. RELEASE stops the event source regardless
 * of object. The tick clock remains shared.
 *
 * Implementation walkthrough:
 * 1. Serve the clock and event protocol.
 * 2. Enforce single subscription before state mutation.
 * 3. Stop event source on release; shared clock rejects exclusive takeover.
 */
int16_t timer_driver_dispatch(struct kos_request *r)
{
	uint32_t now;
	int16_t copied;

	/*
	 * Phase 1 — Serve the clock and event protocol.
	 */
	switch (r->op) {
	case KTIMER_OP_NOW:
		now = timer_counts_now();
		r->reply_de = (uint16_t)now;
		r->reply_bc = (uint16_t)(now >> 16);
		return 0;
	case KTIMER_OP_INFO:
		if ((KOS_REQ_DIR(r) & KOS_IPC_DIR_OUT) == 0u ||
		    KOS_REQ_LENGTH(r) < KTIMER_INFO_SIZE) {
			return (int16_t)-KOS_EINVAL;
		}
		copied = kos_copy_out(r->token, 0u, timer_info, KTIMER_INFO_SIZE);
		return copied < 0 ? copied : 0;
	case KTIMER_OP_EVENT:
		return (int16_t)timer_event_arm((uint32_t)r->de | ((uint32_t)r->hl << 16));
	/*
	 * Phase 2 — Enforce single subscription before state mutation.
	 */
	case KOS_OP_SUBSCRIBE:
		/*
		 * DE = the subscription id, 0 when it went away. One event source: a
		 * second subscriber is refused.
		 */
		if (r->de != 0u && timer_event_subscribed() != 0u) {
			return (int16_t)-KOS_EBUSY;
		}
		timer_event_subscribe((uint8_t)r->de);
		return 0;
	/*
	 * Phase 3 — Stop event source on release; shared clock rejects exclusive
	 * takeover.
	 */
	case KOS_OP_RELEASE:
		/*
		 * The handle (and with it the subscription) went away: the channel stops,
		 * whatever object the release named.
		 */
		timer_event_release();
		return 0;
	case KOS_OP_ACQUIRE:
		/*
		 * The clock has no exclusive mode: the tick keeps running for everyone, so
		 * an exclusive bind is refused.
		 */
		return (int16_t)-KOS_ENOTSUP;
	default:
		return (int16_t)-KOS_EINVAL;
	}
}

/**
 * Store nonnull boot API, claim CTC2 tick then CTC3 event handler. Return 1 on
 * either refusal,0 complete. A failed second claim does not release the first;
 * loader treats failure as fatal boot state, not recoverable rollback.
 *
 * Implementation walkthrough:
 * 1. Publish API before claiming tick handler that may run.
 * 2. Claim tick first; failure returns without event claim.
 * 3. Claim event second; refusal leaves tick claim for fatal-boot handling.
 */
uint8_t timer_driver_init(const struct driver_boot *boot)
{
	/*
	 * Two sources, one in-image handler each: the tick's channel and the event
	 * timer's. The nucleus keeps the IM2 vectoring, the ISR stack and the final
	 * RETI and enters each handler in this driver's window; event_post is reached
	 * through the same table.
	 */
	/*
	 * Phase 1 — Publish API before claiming tick handler that may run.
	 */
	timer_driver_api = boot->api;
	/*
	 * Phase 2 — Claim tick first; failure returns without event claim.
	 */
	if (boot->api->irq_claim(KOS_IRQ_CTC2,
				 (uint16_t)timer_irq_handler, 0u) != 0) {
		return 1u;
	}
	/*
	 * Phase 3 — Claim event second; refusal leaves tick claim for fatal-boot
	 * handling.
	 */
	if (boot->api->irq_claim(KOS_IRQ_CTC3,
				 (uint16_t)timer_event_irq_handler, 0u) != 0) {
		return 1u;
	}
	return 0u;
}
