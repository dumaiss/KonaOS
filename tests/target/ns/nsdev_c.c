/* KonaOS namespace acceptance: the synthetic publisher's C endpoint (test
 * artifact).
 *
 * The second endpoint of the `nsdev` image (tests/ns/manifests/nsdev.json,
 * class NS_CLASS_C, "abi": "c"): a C handler entered through the shim the
 * build generates from its endpoint record.  It exists to prove, from a raw
 * RST 20h client, what the shim and the token services promise
 * (tests/target/include/ns_test.h):
 *
 *   NS_C_OP_IY      the body loads IY itself; the client's IY must still
 *                   hold its buffer word when the call returns
 *   NS_C_OP_COPY    kos_copy_in then kos_copy_out on an INOUT buffer
 *   NS_C_OP_BORROW  kos_borrow of the same buffer, read and written in
 *                   place through the borrowed window
 *   NS_C_OP_BORROW_KEEP  kos_borrow and return without kos_borrow_release:
 *                   the endpoint's return ends the borrow
 *   NS_C_OP_NEST    a peer call to this endpoint itself (it is reentrant
 *                   and its own dependency) with the request's buffer
 *                   forwarded and op NS_C_OP_BORROW, so the inner request
 *                   borrows at depth 2 after an earlier request returned
 *                   holding a borrow at depth 1
 */

#include "kos/errno.h"
#include "driver.h"
#include "ns_test.h"

/* Bytes NS_C_OP_COPY moves at most. */
#define NS_C_COPY_MAX 16u

static uint8_t nsdev_c_bytes[NS_C_COPY_MAX];

/**
 * This endpoint's own number, resolved from the image's dependency on its
 * own class (tests/ns/manifests/nsdev.json); _nsdev_init stores it.
 */
uint8_t nsdev_c_self;

/**
 * NS_C_OP_NEST: call this endpoint again with op NS_C_OP_BORROW and the
 * request's INOUT buffer forwarded whole.  Returns the inner result with its
 * reply DE, or the peer call's refusal.
 */
static int16_t nsdev_c_nest(struct kos_request *r)
{
	struct kos_ipc_msg msg;
	int16_t result;

	msg.op = NS_C_OP_BORROW;
	msg.object = 0u;
	msg.de = 0u;
	msg.hl = 0u;
	msg.buffer = r->token;
	msg.word = (uint16_t)(r->word | KOS_IPC_BUF_FORWARD);
	msg.reply_de = 0u;
	msg.reply_bc = 0u;
	result = kos_ipc_call(nsdev_c_self, &msg);
	r->reply_de = msg.reply_de;
	return result;
}

/**
 * Load a value of the body's own into IY.  SDCC treats IY as caller-saved,
 * so nothing in a C body promises to keep a client's buffer word: only the
 * shim around the body does.
 */
static void nsdev_c_clobber_iy(void) __naked
{
	__asm
	ld	iy,#0xA55A
	ret
	__endasm;
}

/**
 * Answer one request of the C endpoint.
 *
 * NS_C_OP_IY returns NS_MAGIC with DE echoed, after loading IY.
 * NS_C_OP_COPY needs an INOUT buffer of 1..NS_C_COPY_MAX bytes: it copies
 * the bytes in, returns their sum, and copies each byte + 1 back out
 * (reply DE = the length).  NS_C_OP_BORROW needs an INOUT buffer: it
 * borrows the first run, returns the run's byte sum, adds 2 to each byte
 * in place, releases the borrow and replies DE = the run length.
 * NS_C_OP_BORROW_KEEP is the same without the release and without the +2.
 * NS_C_OP_NEST needs an INOUT buffer and answers what the inner
 * NS_C_OP_BORROW answers (EBUSY when the borrow is refused).  EINVAL for a
 * wrong buffer or unknown op; a service refusal is returned as is.
 */
int16_t nsdev_c_dispatch(struct kos_request *r)
{
	uint8_t op = r->op;
	uint16_t length = KOS_REQ_LENGTH(r);
	uint16_t sum = 0u;
	uint16_t run;
	uint16_t i;
	int16_t result;
	uint8_t *at;

	/* A compare chain, not a switch: SDCC's table form for five cases
	 * indexes through DE, which the placement check does not admit. */
	if (op == NS_C_OP_IY) {
		nsdev_c_clobber_iy();
		r->reply_de = r->de;
		return (int16_t)NS_MAGIC;
	}
	if (op == NS_C_OP_COPY) {
		if (KOS_REQ_DIR(r) != KOS_IPC_DIR_INOUT || length == 0u ||
		    length > NS_C_COPY_MAX) {
			return (int16_t)-KOS_EINVAL;
		}
		result = kos_copy_in(r->token, 0u, nsdev_c_bytes, length);
		if (result < 0) {
			return result;
		}
		for (i = 0u; i < length; ++i) {
			sum = (uint16_t)(sum + nsdev_c_bytes[i]);
			nsdev_c_bytes[i] = (uint8_t)(nsdev_c_bytes[i] + 1u);
		}
		result = kos_copy_out(r->token, 0u, nsdev_c_bytes, length);
		if (result < 0) {
			return result;
		}
		r->reply_de = length;
		return (int16_t)sum;
	}
	if (op != NS_C_OP_BORROW && op != NS_C_OP_BORROW_KEEP &&
	    op != NS_C_OP_NEST) {
		return (int16_t)-KOS_EINVAL;
	}
	if (KOS_REQ_DIR(r) != KOS_IPC_DIR_INOUT || length == 0u) {
		return (int16_t)-KOS_EINVAL;
	}
	if (op == NS_C_OP_NEST) {
		return nsdev_c_nest(r);
	}
	at = kos_borrow(r->token, 0u, length, KOS_IPC_DIR_INOUT, &run);
	if (at == (uint8_t *)0) {
		return (int16_t)-KOS_EBUSY;
	}
	for (i = 0u; i < run; ++i) {
		sum = (uint16_t)(sum + at[i]);
		if (op == NS_C_OP_BORROW) {
			at[i] = (uint8_t)(at[i] + 2u);
		}
	}
	if (op == NS_C_OP_BORROW) {
		kos_borrow_release();
	}
	r->reply_de = run;
	return (int16_t)sum;
}
