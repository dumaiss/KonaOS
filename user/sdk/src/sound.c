/**
 * sound.c: SDK implementation/contracts. Public declarations own
 * caller-facing behavior; definitions document local state and ordering.
 */

#include "kos.h"

#include "kos/sound.h"

/**
 * One SOUND call: op, with the buffer (length bytes, direction dir) as the
 * request's buffer, or no buffer for length 0. The buffer stays stable until
 * the reply. Handle narrows to8bits.
 */
static int sound_call(int handle, uint8_t op, const void *buffer,
		      uint16_t length, uint8_t dir)
{
	struct kos_msg msg;

	msg.op = op;
	msg.de = 0u;
	msg.hl = 0u;
	msg.buffer = (void *)buffer;
	msg.word = length == 0u ? 0u : KOS_IPC_BUF_WORD(dir, length);
	return kos_call((unsigned char)handle, &msg);
}

/**
 *  Bind SOUND with optional exclusive flag, validate type and return owned
 * handle.
 * @see user/sdk/include/kos/sound.h for caller contract.
 */
int sound_open(unsigned char exclusive)
{
	unsigned char type = 0u;
	int handle = bind("/dev/sound",
			  exclusive != 0u ? KOS_BIND_EXCLUSIVE : 0u, &type);

	if (handle < 0) {
		return handle;
	}
	if (type != KOS_TYPE_SOUND) {
		(void)unbind((unsigned char)handle);
		return -KOS_EINVAL;
	}
	return handle;
}

/**
 *  Unbind narrowed handle and return result; exclusive driver release attempts
 * reset.
 * @see user/sdk/include/kos/sound.h for caller contract.
 */
int sound_close(int handle)
{
	return unbind((unsigned char)handle);
}

/**
 *  Reject null info; send INFO with info as the request's 24-byte OUT buffer,
 * which the driver fills; return0 or negative result.
 * @see user/sdk/include/kos/sound.h for caller contract.
 */
int sound_info(int handle, struct ksound_info *info)
{
	int result;

	if (info == (struct ksound_info *)0) {
		return -KOS_EINVAL;
	}
	result = sound_call(handle, KSOUND_OP_INFO, info,
			    sizeof(struct ksound_info), KOS_IPC_DIR_OUT);
	return result < 0 ? result : 0;
}

/**
 *  Require readable count write-pairs (NULL accepted when count0); split into
 * requests of at most 4096 bytes (the IN buffer limit).
 * @see user/sdk/include/kos/sound.h for caller contract.
 */
int sound_write(int handle, const struct ksound_write *writes,
		unsigned int count)
{
	const uint8_t *at = (const uint8_t *)writes;
	unsigned int left = count;
	unsigned int done = 0u;

	if (writes == (const struct ksound_write *)0 && count != 0u) {
		return -KOS_EINVAL;
	}
	while (left != 0u) {
		unsigned int chunk = left;
		int result;

		if (chunk > KOS_IPC_BUF_MAX / sizeof(struct ksound_write)) {
			chunk = KOS_IPC_BUF_MAX / sizeof(struct ksound_write);
		}
		result = sound_call(handle, KSOUND_OP_WRITE, at,
				    (uint16_t)(chunk * 2u), KOS_IPC_DIR_IN);
		if (result < 0) {
			return done != 0u ? (int)done : result;
		}
		at += chunk * 2u;
		done += chunk;
		left -= chunk;
	}
	return (int)done;
}

/**
 *  Send buffer-free SOUND RESET and return provider result.
 * @see user/sdk/include/kos/sound.h for caller contract.
 */
int sound_reset(int handle)
{
	return sound_call(handle, KSOUND_OP_RESET, (const void *)0, 0u, 0u);
}
