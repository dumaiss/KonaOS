/**
 * fs_ns.c: SDK implementation/contracts. Public declarations own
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
