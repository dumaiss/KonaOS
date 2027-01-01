/**
 * fs.c: SDK implementation/contracts. Public declarations own
 * caller-facing behavior; definitions document local state and ordering.
 */

#include "kos.h"
#include "kos/protocol.h"
#include "kos_internal.h"

/**
 * One FILE call with a whole-buffer transfer: op on the channel, the buffer
 * (length 1..4096, direction dir) as the request's buffer.  Returns the
 * provider's count or status, or -errno for a refusal.  The caller owns the
 * buffer for the synchronous call.
 */
static int kfs_call(unsigned char handle, unsigned char op, void *buffer,
		    unsigned int length, unsigned char dir)
{
	struct kos_msg msg;

	msg.op = op;
	msg.de = 0u;
	msg.hl = 0u;
	msg.buffer = buffer;
	msg.word = KOS_IPC_BUF_WORD(dir, length);
	return kos_call(handle, &msg);
}

/**
 *  Bind path with supplied FILE flags and check resolved type.
 * @see user/sdk/include/kos/fs.h for caller contract.
 */
int open(const char *path, unsigned char flags)
{
	unsigned char type = 0u;
	int handle = bind(path, (unsigned int)flags, &type);

	if (handle < 0) {
		return handle;
	}
	if (type != KOS_TYPE_FILE) {
		(void)unbind((unsigned char)handle);
		return -KOS_EINVAL;
	}
	return handle;
}

/**
 *  Reject handle below first ordinary bound number; otherwise narrow to8bits
 * and unbind.
 * @see user/sdk/include/kos/fs.h for caller contract.
 */
int close(unsigned int handle)
{
	if (handle < KOS_HANDLE_FIRST_BOUND) {
		return -KOS_EINVAL;
	}
	return unbind((unsigned char)handle);
}

/* One IOCFAT ringful per FILE request. Each completed return lets normal
 * scheduling run before the next sector. Keep the whole IPC span check
 * ahead of the first transfer, including the 16-bit wrap case. */
#define KFS_SLICE 512u

static int kfs_transfer(unsigned char handle, unsigned char op, void *buffer,
			unsigned int length, unsigned char dir)
{
	unsigned int done = 0u;
	unsigned int base = (unsigned int)buffer;

	if (length == 0u || length > KOS_IPC_BUF_MAX ||
	    base < KOS_USER_BUFFER_BASE || base > KOS_USER_BUFFER_END - length)
		return -KOS_EINVAL;

	/* Operations 0/1 have provider-specific meanings. Preserve a single
	 * message for any other protocol, including a failed type query. */
	if (length <= KFS_SLICE || channel_control(handle, KOS_CHANNEL_TYPE) != KOS_TYPE_FILE)
		return kfs_call(handle, op, buffer, length, dir);

	while (done < length) {
		unsigned int count = length - done;
		int n;

		if (count > KFS_SLICE) count = KFS_SLICE;
		n = kfs_call(handle, op, (unsigned char *)buffer + done, count, dir);
		if (n < 0) return done ? (int)done : n;
		done += (unsigned int)n;
		if ((unsigned int)n < count) break;
	}
	return (int)done;
}

/** Read into the caller's OUT buffer. See kos/fs.h for short counts. */
int read(unsigned int handle, void *buffer, unsigned int length)
{
	return kfs_transfer((unsigned char)handle, KFILE_OP_READ, buffer, length,
			    KOS_IPC_DIR_OUT);
}

/** Write from the caller's IN buffer. See kos/fs.h for short counts. */
int write(unsigned int handle, const void *buffer, unsigned int length)
{
	return kfs_transfer((unsigned char)handle, KFILE_OP_WRITE, (void *)buffer,
			    length, KOS_IPC_DIR_IN);
}

/**
 * Send the origin followed by the signed 32-bit offset in the IN buffer.
 * @see user/sdk/include/kos/fs.h for caller contract.
 */
long seek(unsigned int handle, long offset, unsigned char whence)
{
	unsigned char request[5];
	struct kos_msg msg;
	int result;

	request[0] = whence;
	request[1] = (unsigned char)((unsigned long)offset & 0xFFu);
	request[2] = (unsigned char)(((unsigned long)offset >> 8) & 0xFFu);
	request[3] = (unsigned char)(((unsigned long)offset >> 16) & 0xFFu);
	request[4] = (unsigned char)(((unsigned long)offset >> 24) & 0xFFu);
	msg.op = KFILE_OP_SEEK;
	msg.de = 0u;
	msg.hl = 0u;
	msg.buffer = request;
	msg.word = KOS_IPC_BUF_WORD(KOS_IPC_DIR_IN, sizeof(request));
	result = kos_call((unsigned char)handle, &msg);
	if (result < 0) {
		return (long)result;
	}
	return (long)((unsigned long)msg.reply_de |
		      ((unsigned long)msg.reply_bc << 16));
}

/**
 *  Send descriptor-free FILE SYNC and return provider result.
 * @see user/sdk/include/kos/fs.h for caller contract.
 */
int sync(unsigned int handle)
{
	struct kos_msg msg;

	msg.op = KFILE_OP_SYNC;
	msg.de = 0u;
	msg.hl = 0u;
	msg.word = 0u;
	return kos_call((unsigned char)handle, &msg);
}
