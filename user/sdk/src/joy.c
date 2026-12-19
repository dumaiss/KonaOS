/**
 * joy.c: SDK implementation/contracts. Public declarations own
 * caller-facing behavior; definitions document local state and ordering.
 */

#include "kos.h"

#include "kos/joy.h"
#include "kos/protocol.h"

/* A channel handle's low five bits are its row in the nucleus's channel
 * table (24 rows); joy_read.asm indexes with them, so the cache has a slot
 * per five-bit value.  A port of 0 marks a handle joy_open did not
 * return. */
#define JOY_HANDLE_SLOTS 32u

/* The name of pad 0; the last character is the pad's digit. */
#define JOY_PATH "/dev/input/joy/0"

/**
 * Per-program 32-slot JOY cache indexed by the handle's row (low five bits).
 * Open publishes pad/port after INFO, close clears port before unbind. Port0
 * means unavailable; arbitrary integer aliases are not validated.
 */
uint8_t joy_port[JOY_HANDLE_SLOTS];
/**
 * Per-program 32-slot JOY cache indexed by the handle's row (low five bits).
 * Open publishes pad/port after INFO, close clears port before unbind. Port0
 * means unavailable; arbitrary integer aliases are not validated.
 */
static uint8_t joy_pad[JOY_HANDLE_SLOTS];

/**
 * One register-only JOY call: the operation, the pad in E. The reply words
 * land in msg; returns the call result. Handle narrows to 8 bits.
 */
static int joy_call(int joy, uint8_t op, uint8_t pad, struct kos_msg *msg)
{
	msg->op = op;
	msg->de = pad;
	msg->hl = 0u;
	msg->word = 0u;
	return kos_call((unsigned char)joy, msg);
}

/**
 *  Accept one-digit pad0..9, bind its namespace name, validate JOY type
 * range and INFO pad count, then cache port/pad and return owned handle.
 * @see user/sdk/include/kos/joy.h for caller contract.
 *
 * Implementation walkthrough:
 * 1. Reject unnameable pad before bind.
 * 2. Bind and check type before reading INFO.
 * 3. Publish cached port/pad only after INFO confirms pad; all other paths
 * attempt unbind.
 */
int joy_open(uint8_t pad)
{
	char path[sizeof(JOY_PATH)];
	struct kos_msg msg;
	unsigned char type = 0u;
	int joy;
	int result;

	/* Phase 1 — Reject unnameable pad before bind. */
	if (pad > 9u) {
		return -KOS_ENOENT;
	}
	memcpy(path, JOY_PATH, sizeof(path));
	path[sizeof(path) - 2u] = (char)('0' + pad);
	/* Phase 2 — Bind and check type before reading INFO. */
	joy = bind(path, 0u, &type);
	if (joy < 0) {
		return joy;
	}
	result = -KOS_EINVAL;
	if (type == KOS_TYPE_JOY) {
		result = joy_call(joy, KJOY_OP_INFO, 0u, &msg);
		if (result >= 0) {
			result = -KOS_EINVAL;
			/* Phase 3 — Publish cached port/pad only after INFO
			 * confirms pad; all other paths attempt unbind.  INFO:
			 * E = pad count, D = pad 0's port, C = pad 1's. */
			if (pad < (uint8_t)msg.reply_de) {
				unsigned int slot = (unsigned int)joy &
						    (JOY_HANDLE_SLOTS - 1u);

				joy_port[slot] = pad == 0u
					? (uint8_t)(msg.reply_de >> 8)
					: (uint8_t)msg.reply_bc;
				joy_pad[slot] = pad;
				return joy;
			}
		}
	}
	(void)unbind((unsigned char)joy);
	return result;
}

/**
 *  Clear cached port at joy&31 BEFORE unbind and return unbind result.
 * @see user/sdk/include/kos/joy.h for caller contract.
 */
int joy_close(int joy)
{
	joy_port[joy & (int)(JOY_HANDLE_SLOTS - 1u)] = 0u;
	return unbind((unsigned char)joy);
}

/**
 *  Reject null raw, otherwise send cached joy_pad[joy&31] to READ and write
 * raw only after nonnegative result.
 * @see user/sdk/include/kos/joy.h for caller contract.
 */
int joy_read_call(int joy, uint8_t *raw)
{
	struct kos_msg msg;
	int result;

	if (raw == (uint8_t *)0) {
		return -KOS_EINVAL;
	}
	result = joy_call(joy, KJOY_OP_READ,
			  joy_pad[joy & (int)(JOY_HANDLE_SLOTS - 1u)], &msg);
	if (result < 0) {
		return result;
	}
	*raw = (uint8_t)msg.reply_de;
	return 0;
}
