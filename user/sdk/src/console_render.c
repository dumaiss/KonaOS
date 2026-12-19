/**
 * console_render.c: SDK implementation/contracts. Public declarations
 * own caller-facing behavior; definitions document local state and ordering.
 */

#include "kos.h"
#include "kos/protocol.h"
#include "kos/console_render.h"
#include "kos_internal.h"

/**
 *  Require nonnull stream and header-size..4096 length, else EINVAL.
 * @see user/sdk/include/kos/console.h for caller contract.
 */
int console_render(const void *stream, unsigned int length)
{
	struct kos_msg msg;
	int result;

	if (stream == (const void *)0 ||
	    length < KCONSOLE_RENDER_HEADER_SIZE ||
	    length > KOS_IPC_BUF_MAX) {
		return -KOS_EINVAL;
	}
	result = console_flush();
	if (result < 0) {
		return result;
	}
	msg.op = KCONSOLE_OP_RENDER;
	msg.de = 0u;
	msg.hl = 0u;
	msg.buffer = (void *)stream;
	msg.word = KOS_IPC_BUF_WORD(KOS_IPC_DIR_IN, length);
	return kos_call(kos_stdout_channel(), &msg);
}
