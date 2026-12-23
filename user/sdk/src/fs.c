/**
 * fs.c: SDK implementation/contracts. Public declarations own
 * caller-facing behavior; definitions document local state and ordering.
 */

#include "kos.h"
#include "kos/protocol.h"
#include "kos_internal.h"

/**
 * Measure a borrowed readable NUL-terminated path of1..127 bytes. Return FFFFh
 * for NULL, empty or overlong path; no normalization or allocation.
 */
static unsigned int kfs_len(const char *path)
{
	unsigned int n = 0;

	if (path == (const char *)0) {
		return 0xFFFFu;
	}
	while (path[n] != '\0') {
		if (n >= (unsigned int)(KOS_PATH_MAX - 1u)) {
			return 0xFFFFu;
		}
		++n;
	}
	if (n == 0u) {
		return 0xFFFFu;
	}
	return n;
}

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
 * One NS_OP system call (kos_scratch): op on the validated path, with
 * RENAME's new name or STAT's destination as the second pointer.  The
 * nucleus resolves both against the CWD.  Returns 0 or -errno; a refusal
 * writes nothing to the caller.
 */
static int kfs_ns_op(unsigned char op, const char *path, unsigned int length,
		     const void *path2, unsigned int length2)
{
	kos_scratch.ns_op.op = op;
	kos_scratch.ns_op.reserved = 0u;
	kos_scratch.ns_op.path = (unsigned int)path;
	kos_scratch.ns_op.length = length;
	kos_scratch.ns_op.path2 = (unsigned int)path2;
	kos_scratch.ns_op.length2 = length2;
	return kos_syscall(KOS_SYSCALL_NS_OP, &kos_scratch.ns_op);
}

/**
 * Validate path and run one name operation through NS_OP.  The provider's
 * mutation can persist even when an error is returned.
 */
static int kfs_path_op(const char *path, unsigned char op)
{
	unsigned int length = kfs_len(path);

	if (length == 0xFFFFu) {
		return -KOS_EINVAL;
	}
	return kfs_ns_op(op, path, length, (const void *)0, 0u);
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

/**
 *  Require nonnull buffer and nonzero length, else EINVAL.
 * @see user/sdk/include/kos/fs.h for caller contract.
 */
int read(unsigned int handle, void *buffer, unsigned int length)
{
	if (buffer == (void *)0 || length == 0u || length > KOS_IPC_BUF_MAX) {
		return -KOS_EINVAL;
	}
	return kfs_call((unsigned char)handle, KFILE_OP_READ, buffer, length,
			KOS_IPC_DIR_OUT);
}

/**
 *  Require nonnull buffer and nonzero length, else EINVAL.
 * @see user/sdk/include/kos/fs.h for caller contract.
 */
int write(unsigned int handle, const void *buffer, unsigned int length)
{
	if (buffer == (const void *)0 || length == 0u || length > KOS_IPC_BUF_MAX) {
		return -KOS_EINVAL;
	}
	return kfs_call((unsigned char)handle, KFILE_OP_WRITE, (void *)buffer,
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

/**
 *  Validate nonnull out and the path, then run NS_OP STAT straight into out.
 * @see user/sdk/include/kos/fs.h for caller contract.
 */
int stat(const char *path, struct kfs_stat *out)
{
	unsigned int length = kfs_len(path);

	if (out == (struct kfs_stat *)0 || length == 0xFFFFu) {
		return -KOS_EINVAL;
	}
	return kfs_ns_op(KFS_OP_STAT, path, length, out, 0u);
}

/**
 *  Validate the nonempty path and run the name operation through NS_OP.
 * @see user/sdk/include/kos/fs.h for caller contract.
 */
int mkdir(const char *path)
{
	return kfs_path_op(path, KFS_OP_MKDIR);
}

/**
 *  Validate the nonempty path and run the name operation through NS_OP.
 * @see user/sdk/include/kos/fs.h for caller contract.
 */
int rmdir(const char *path)
{
	return kfs_path_op(path, KFS_OP_RMDIR);
}

/**
 *  Validate the nonempty path and run the name operation through NS_OP.
 * @see user/sdk/include/kos/fs.h for caller contract.
 */
int unlink(const char *path)
{
	return kfs_path_op(path, KFS_OP_UNLINK);
}

/**
 *  Validate both paths and run NS_OP RENAME with the new name as the second
 * path.
 * @see user/sdk/include/kos/fs.h for caller contract.
 */
int rename(const char *oldpath, const char *newpath)
{
	unsigned int from_len = kfs_len(oldpath);
	unsigned int to_len = kfs_len(newpath);

	if (from_len == 0xFFFFu || to_len == 0xFFFFu) {
		return -KOS_EINVAL;
	}
	return kfs_ns_op(KFS_OP_RENAME, oldpath, from_len, newpath, to_len);
}
