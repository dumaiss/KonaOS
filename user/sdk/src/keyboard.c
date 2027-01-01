/** Synchronous INPUT requests on an explicit process-owned keyboard channel. */
#include "kos.h"
#include "kos/keyboard.h"
#include "kos/protocol.h"

/** Check the publication type before transferring channel ownership. */
int keyboard_open(void)
{
	unsigned char type = 0u;
	int handle = bind("/dev/input/keyboard", 0u, &type);

	if (handle < 0) {
		return handle;
	}
	if (type != KOS_TYPE_INPUT) {
		(void)unbind((unsigned char)handle);
		return -KOS_EINVAL;
	}
	return handle;
}

/**
 * Reject invalid integers before narrowing. Never infer success or retry
 * from the refusal flag. Both a refusal and a provider error carry -errno.
 * Only READ_TEXT supplies a validated nonzero output length.
 */
static int keyboard_call(int handle, uint8_t op, uint8_t *dst, unsigned int length)
{
	struct kos_msg msg;

	if (handle <= 0 || handle > 255) {
		return -KOS_EINVAL;
	}
	msg.op = op;
	msg.de = 0u;
	msg.hl = 0u;
	msg.buffer = dst;
	msg.word = length == 0u ? 0u : KOS_IPC_BUF_WORD(KOS_IPC_DIR_OUT, length);
	return kos_call((unsigned char)handle, &msg);
}

/** The provider takes what has room. */
int keyboard_type(int handle, const void *text, unsigned int length)
{
	struct kos_msg msg;

	if (length == 0u) {
		return 0;
	}
	if (handle <= 0 || handle > 255 || text == (const void *)0 ||
	    length > KOS_IPC_BUF_MAX) {
		return -KOS_EINVAL;
	}
	msg.op = KHID_OP_TYPE;
	msg.de = 0u;
	msg.hl = 0u;
	msg.buffer = (void *)text;
	msg.word = KOS_IPC_BUF_WORD(KOS_IPC_DIR_IN, length);
	return kos_call((unsigned char)handle, &msg);
}

/** The HID ring retains any bytes fetched by this call. */
int keyboard_poll(int handle)
{
	return keyboard_call(handle, KHID_OP_POLL, 0, 0u);
}

/** Keep the signed result intact, including -KOS_EAGAIN. */
int keyboard_getc(int handle)
{
	return keyboard_call(handle, KHID_OP_GETC, 0, 0u);
}

/** Reject oversize lengths before encoding the descriptor direction bits. */
int keyboard_read(int handle, uint8_t *dst, unsigned int length)
{
	if (length == 0u) {
		return 0;
	}
	if (dst == (uint8_t *)0 || length > KOS_IPC_BUF_MAX) {
		return -KOS_EINVAL;
	}
	return keyboard_call(handle, KHID_OP_READ_TEXT, dst, length);
}

/** An integer outside the channel byte range must never alias another handle. */
int keyboard_close(int handle)
{
	if (handle <= 0 || handle > 255) {
		return -KOS_EINVAL;
	}
	return unbind((unsigned char)handle);
}
