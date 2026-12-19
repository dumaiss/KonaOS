/**
 * console_info.c: SDK implementation/contracts. Public declarations own
 * caller-facing behavior; definitions document local state and ordering.
 */

#include "kos.h"
#include "kos/protocol.h"
#include "kos_internal.h"

/**
 *  Require nonnull writable out; send INFO on the standard output channel
 * with out as the request's OUT buffer, which the console fills.
 * @see user/sdk/include/kos/console.h for caller contract.
 */
int console_info(struct kconsole_info *out)
{
	struct kos_msg msg;
	int result;

	if (out == (struct kconsole_info *)0) {
		return -KOS_EINVAL;
	}
	msg.op = KCONSOLE_OP_INFO;
	msg.de = 0u;
	msg.hl = 0u;
	msg.buffer = out;
	msg.word = KOS_IPC_BUF_WORD(KOS_IPC_DIR_OUT, sizeof(struct kconsole_info));
	result = kos_call(kos_stdout_channel(), &msg);
	return result < 0 ? result : 0;
}
