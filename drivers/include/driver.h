/*
 * Resident-driver interface: the provider side of the channel call
 * (kernel/ipc/ipc_call.asm, DESIGN §1.2, §4 and §6).
 *
 * An endpoint is a handler.  The dispatcher enters it with the request in
 * registers, on the driver stack, with the endpoint's CODE pair at windows
 * 3-4 and its declared DATA pages at windows 5-6:
 *
 *   A   caller identity: a user's pid (0-6); KOS_IPC_CALLER_PROVIDER (80h)
 *       | the calling endpoint for a driver's peer call; 80h alone for the
 *       nucleus
 *   B   operation        C   object (the bound instance, from the channel)
 *   DE, HL  the caller's two argument words
 *   IY  buffer word (KOS_IPC_BUF_*): 0 = no buffer
 *   IX  request token: bits 13-15 the request index, bits 0-12 zero
 *
 * and returns HL = signed result (negative = -errno), DE and BC = two reply
 * words.  An assembly handler ("abi": "register" in its manifest) takes the
 * registers directly; it must preserve IY and may use everything else.  A C
 * handler ("abi": "c") is `int16_t body(struct kos_request *r)`, entered
 * through a shim the build generates from the endpoint record: the shim
 * saves IY, builds the struct kos_request on the driver stack and returns
 * the body's result with r->reply_de and r->reply_bc (zero unless set).
 *
 * The caller's buffer is never named by address.  A handler reaches it only
 * through the request token: kos_copy_in, kos_copy_out, kos_bulk_copy_out
 * and kos_borrow below, or a forward of a sub-range to a peer
 * (KOS_IPC_BUF_FORWARD).  These and kos_ipc_call are direct calls into the
 * fixed nucleus; the remaining services travel in the driver_api table the
 * init entry receives. A token is valid only during its request; a later
 * request at the same depth can reuse the token value. Do not retain it
 * after return.
 */

#ifndef KONAOS_IPC_H
#define KONAOS_IPC_H

#include "kos/ipc.h"
#include "kos/types.h"

/*
 * Bound of the resolved dependency array the loader installs
 * (MOD_MAX_DEPENDENCIES, formats/include/mod.h).
 */
#define KOS_IPC_DRIVER_MAX_DEPS 8u

/*
 * The logical IRQ sources a resident driver may claim with `irq_claim` (the
 * executive's irq_source_t numbering, kernel/include/irq_types.h). A source id
 * is not a vector byte: the platform wiring is kernel data.
 */
#define KOS_IRQ_CTC0   0u
#define KOS_IRQ_CTC1   1u
#define KOS_IRQ_CTC2   2u
#define KOS_IRQ_CTC3   3u
#define KOS_IRQ_SIO0   4u
#define KOS_IRQ_SIO1   5u
#define KOS_IRQ_VDP_FF 6u

/**
 * One request as a C handler sees it (16 bytes on the driver stack, built by
 * the generated shim's fixed half, kos_c_enter in kernel/ipc/ipc_call.asm).
 * `pad` is scratch.  The handler may write any field; only reply_de and
 * reply_bc are returned.  DE and HL are adjacent, so a 32-bit argument
 * (DE low, HL high) reads as one little-endian value at `de`.
 */
struct kos_request {
	uint8_t pad;       /* F at entry, meaningless                     */
	uint8_t caller;    /* A: caller identity                          */
	uint8_t object;    /* C                                           */
	uint8_t op;        /* B                                           */
	uint16_t token;    /* IX: the request token                       */
	uint16_t reply_de; /* out: returned in DE                         */
	uint16_t reply_bc; /* out: returned in BC                         */
	uint16_t word;     /* IY: the buffer word, 0 = none               */
	uint16_t de;       /* DE                                          */
	uint16_t hl;       /* HL                                          */
};

#if defined(__SDCC)
_Static_assert(sizeof(struct kos_request) == 16u &&
	       __builtin_offsetof(struct kos_request, caller) == 1u &&
	       __builtin_offsetof(struct kos_request, object) == 2u &&
	       __builtin_offsetof(struct kos_request, op) == 3u &&
	       __builtin_offsetof(struct kos_request, token) == 4u &&
	       __builtin_offsetof(struct kos_request, reply_de) == 6u &&
	       __builtin_offsetof(struct kos_request, reply_bc) == 8u &&
	       __builtin_offsetof(struct kos_request, word) == 10u &&
	       __builtin_offsetof(struct kos_request, de) == 12u &&
	       __builtin_offsetof(struct kos_request, hl) == 14u,
	       "struct kos_request is the handler shim's stack image");
#endif

/** The request's buffer direction (KOS_IPC_DIR_*), 0 when it has none. */
#define KOS_REQ_DIR(r)    ((uint8_t)((r)->word >> 14))
/** The request's buffer length (1-4096), 0 when it has none. */
#define KOS_REQ_LENGTH(r) ((uint16_t)((r)->word & KOS_IPC_BUF_LENGTH_MASK))

/** A message for a peer call (kos_ipc_call), and the callee's reply. */
struct kos_ipc_msg {
	uint8_t op;        /* B                                           */
	uint8_t object;    /* C                                           */
	uint16_t de;       /* DE                                          */
	uint16_t hl;       /* HL                                          */
	uint16_t buffer;   /* IX: buffer address, or with KOS_IPC_BUF_FORWARD
			    * in word: the caller's own token + an offset */
	uint16_t word;     /* IY: buffer word, 0 = none                   */
	uint16_t reply_de; /* out: the callee's DE                        */
	uint16_t reply_bc; /* out: the callee's BC                        */
};

/**
 * Peer call to endpoint (a resolved dependency number) with msg's registers.
 * Returns the callee's HL with its DE and BC in msg->reply_de/reply_bc, or
 * -errno for a structural refusal that never reached the callee: ENODEV
 * (absent endpoint), EBUSY (busy endpoint, or called from an IRQ handler),
 * ENOSPC (nesting depth), EINVAL (buffer).  A direct buffer (word without
 * KOS_IPC_BUF_FORWARD) names the caller's own memory as mapped now; a
 * forward names a sub-range of the caller's own live request: buffer =
 * token + offset, and the direction must be one that request grants.  The
 * caller's windows 3-6 and IFF are restored; IX and IY are preserved.
 */
int16_t kos_ipc_call(uint8_t endpoint, struct kos_ipc_msg *msg);

/**
 * Copy length bytes at offset of the request's buffer into dst (provider
 * memory).  Returns length, or -EINVAL (bad token, a buffer that does not
 * grant IN, offset + length beyond it, a dst range that wraps or crosses
 * C000h, or the caller's stack inside the window the copy borrows) or
 * -EBUSY (inside an IRQ handler).  dst may lie in the driver windows, the
 * fixed nucleus or the driver stack; the copy borrows window 6 (window 5
 * when dst lies at C000h or above) and restores it.  The caller's SP must
 * lie outside the borrowed window - the driver stack, fixed memory, or the
 * window of dst itself - because the copy pushes onto that stack while the
 * window shows the caller page.
 */
int16_t kos_copy_in(uint16_t token, uint16_t offset, void *dst,
		    uint16_t length);

/** As kos_copy_in, from provider memory src to the buffer (OUT). */
int16_t kos_copy_out(uint16_t token, uint16_t offset, const void *src,
		     uint16_t length);

/**
 * The bulk callbacks: each driver image may own one bulk extent (manifest
 * placement in driver_cache or driver_font), sized at link time.  The owner
 * of a call is the endpoint whose request is running (the innermost live
 * request), or the image being initialized; a driver reaches only its own
 * extent.  All three refuse -EBUSY inside an IRQ handler or while a font
 * span (bulk_map) is open, and -EINVAL for a driver without a cache extent,
 * offset + length beyond the extent, or a hot address range outside
 * 6000h-DFFFh (or wrapping).  They return length.
 *
 *   bulk_read(offset, dst, length)   cache bytes to hot driver memory
 *   bulk_write(offset, src, length)  hot driver memory to the cache
 *   kos_bulk_copy_out(token, offset, bulk, length)
 *                                    cache bytes at bulk straight into the
 *                                    request's OUT buffer at offset, with
 *                                    the token rules of kos_copy_out
 *
 * The copies run on the nucleus copy stack through two copy windows and
 * restore every window they borrow.
 */
int16_t kos_bulk_copy_out(uint16_t token, uint16_t offset, uint16_t bulk,
			  uint16_t length);

/**
 * Borrow (DESIGN §4.3): map the caller page that holds offset of the
 * request's buffer into the DATA window the running endpoint does not
 * declare (6, else 5) and return the window address of the range, clamped
 * to that page, with the clamped length in *len. Returns NULL for a bad
 * token or direction, an empty or out-of-range request, an IRQ handler or
 * active font span, an outer request's loan, or an endpoint that declares
 * both DATA windows. A successful new borrow replaces this request's own
 * loan. A refusal leaves that loan and *len intact.
 *
 * The caller owns the borrowed address until replacement, release, or
 * return. Keep the caller's stack and *len outside the borrowed window.
 */
uint8_t *kos_borrow(uint16_t token, uint16_t offset, uint16_t length,
		    uint8_t dir, uint16_t *len);

/**
 * In foreground provider context, restore this request's lent DATA window
 * if it holds a loan. IRQ handlers must leave the foreground loan intact.
 */
void kos_borrow_release(void);

/**
 * Callback table for the services that do not name a request: the init
 * entry receives it in struct driver_boot; drivers keep the pointer.
 * Packed 16-bit function pointers in this order; no version field.
 */
struct driver_api {

	/** Cache bytes to hot driver memory; see the bulk callbacks above. */
	int16_t (*bulk_read)(uint16_t offset, uint16_t dst, uint16_t length);

	/** Hot driver memory to the cache; see the bulk callbacks above. */
	int16_t (*bulk_write)(uint16_t offset, uint16_t src, uint16_t length);

	/**
	 * Attempt one common-resident early-console byte; bounded transmitter
	 * timeout can silently drop it. No result, allocation or buffer access;
	 * independent of resident console ownership.
	 */
	void (*console_putc)(uint8_t byte);

	/**
	 * Sample SIO0/B RR0 and return 1 when RX data is available, else 0; no
	 * byte is consumed. This directly accesses the early-console channel.
	 */
	int8_t (*console_poll)(void);

	/**
	 * Read SIO0/B data unconditionally and return its byte as int8_t.
	 * Caller polls first; high-bit bytes appear negative in this callback
	 * type. No readiness check.
	 */
	int8_t (*console_getc)(void);

	/**
	 * Claim source with a handler in 6000h..9FFFh (the claiming endpoint's
	 * CODE pair) and an arbitrary context.  The handler runs with that
	 * CODE pair, the driver-state page at window 5 and the endpoint's
	 * window-6 page (else the manager page).  Invalid source/entry or no
	 * running endpoint returns EINVAL, occupied source or executive
	 * refusal EBUSY.  Caller keeps code/context resident; no per-process
	 * cleanup. In IRQ context kos_copy_*, kos_bulk_copy_out, the bulk
	 * callbacks and kos_ipc_call refuse EBUSY. kos_borrow returns NULL.
	 * Do not call the foreground-only kos_borrow_release from the handler.
	 */
	int8_t (*irq_claim)(uint8_t source, uint16_t handler,
			    uint16_t context);

	/**
	 * Release executive source and clear driver entry/context on success.
	 * Invalid source or executive refusal returns ENOENT; no owner identity
	 * check is added here. Handler must not be executing when its storage
	 * is repurposed.
	 */
	int8_t (*irq_release)(uint8_t source);

	/**
	 * Post sub through event engine using interrupted/foreground identity.
	 * Ignore foreground posts inside a font span; IRQ posts may proceed
	 * because that span belongs to interrupted code. Invalid subscription
	 * handling belongs to event engine; no queue delivery occurs here.
	 */
	void (*event_post)(uint16_t sub);

	/**
	 * Map the running endpoint's font extent at system entry 0 and save the
	 * prior page. Return 0, or EBUSY inside an IRQ handler, for an endpoint
	 * without a font extent or an already-open span. Caller code and stack
	 * stay in the driver windows or fixed memory. While the span is open
	 * the bulk callbacks, kos_bulk_copy_out and kos_borrow refuse, and a
	 * foreground event_post is ignored. Release the span when finished.
	 * The dispatcher restores entry 0 if the owning request returns with
	 * the span still open. Nested returns leave the outer span mapped.
	 */
	int16_t (*bulk_map)(void);

	/**
	 * Restore saved entry 0 and clear the current request or initializer's
	 * span. Closed spans, spans owned by another request, and IRQ calls are
	 * no-ops. No IFF change or result.
	 */
	void (*bulk_unmap)(void);
};

/**
 * Module-facing packed init bundle with stable field order. Nucleus owns
 * permanent api table and fixed bundle. deps points to mutable manifest-order
 * endpoint numbers, unused tail zero, overwritten for each image init; drivers
 * copy values retained afterward. Neither pointer transfers ownership.
 */
struct driver_boot {
	const struct driver_api *api;
	const uint8_t *deps;
};

/*
 * The container's init entry: `uint8_t init(const struct driver_boot *)`,
 * returning 0 when the driver is initialized. A non-zero status is an explicit
 * boot failure: the loader refuses the image and the nucleus stops on the
 * early console (5.3).  Init runs at depth 0 on the boot stack with the
 * image's CODE and DATA mapped; it may call its dependencies with
 * kos_ipc_call (the callee sees the nucleus as its caller).
 */
typedef uint8_t (*driver_init_fn)(const struct driver_boot *boot);

/**
 * Copy count bytes forward from borrowed readable src to writable dst. Caller
 * validates visible extents and avoids overlap requiring backward copy. count
 * 0 touches no bytes; no failure/ownership transfer. SDCC helper consumes
 * stack count and clobbers AF/BC/DE/HL, preserving IX/IY as documented in
 * drivers/runtime/sdcc_indirect_calls.asm. No whole-call timing bound is
 * promised.
 */
void kos_block_copy(void *dst, const void *src, uint16_t count);

#endif /* KONAOS_IPC_H */
