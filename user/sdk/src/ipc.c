/**
 * ipc.c: SDK implementation/contracts. Public declarations own
 * caller-facing behavior; definitions document local state and ordering.
 */

#include "kos.h"

#include "kos_internal.h"

/**
 * SDK runtime/nsgate-owned low0100h..1FFFh singleton marshaling storage. C
 * wrappers stage the block and read the reply around kos_syscall; use is
 * serialized. Event trampoline temporarily saves this section only; pointers
 * inside borrow caller storage.
 */
extern struct kos_bind_args kos_bind_block;
/**
 * SDK runtime/nsgate-owned low0100h..1FFFh singleton marshaling storage. C
 * wrappers stage the block and read the reply around kos_syscall; use is
 * serialized. Event trampoline temporarily saves this section only; pointers
 * inside borrow caller storage.
 */
extern struct kos_unbind_args kos_unbind_block;
/**
 * SDK runtime/nsgate-owned low0100h..1FFFh singleton marshaling storage. C
 * wrappers stage the block and read the reply around kos_syscall; use is
 * serialized. Event trampoline temporarily saves this section only; pointers
 * inside borrow caller storage.
 */
extern struct kos_ns_enum_args kos_ns_enum_block;
/**
 * SDK runtime/nsgate-owned low0100h..1FFFh singleton marshaling storage. C
 * wrappers stage the block and read the reply around kos_syscall; use is
 * serialized. Event trampoline temporarily saves this section only; pointers
 * inside borrow caller storage.
 */
extern struct kos_chdir_args kos_chdir_block;
/**
 * SDK runtime/nsgate-owned low0100h..1FFFh singleton marshaling storage. C
 * wrappers stage the block and read the reply around kos_syscall; use is
 * serialized. Event trampoline temporarily saves this section only; pointers
 * inside borrow caller storage.
 */
extern struct kos_getcwd_args kos_getcwd_block;

/**
 * Measure a borrowed readable NUL-terminated path of1..127 bytes. Return FFFFh
 * for NULL, empty or overlong path; no normalization or allocation.
 */
static unsigned int src_path_len(const char *path)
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
 *  Validate borrowed path1..127, stage shared BIND block and return handle or
 * negative error.
 * @see user/sdk/include/kos/ipc.h for caller contract.
 */
int bind(const char *path, unsigned int flags, unsigned char *type)
{
	unsigned int length = src_path_len(path);
	int result;

	if (length == 0xFFFFu) {
		return -KOS_EINVAL;
	}
	kos_bind_block.path = (unsigned int)path;
	kos_bind_block.length = length;
	kos_bind_block.flags = flags;
	kos_bind_block.type = 0u;
	kos_bind_block.reserved = 0u;
	result = kos_syscall(KOS_SYSCALL_BIND, &kos_bind_block);
	if (result >= 0 && type != (unsigned char *)0) {
		*type = kos_bind_block.type;
	}
	return result;
}

/** Share the BIND argument window without evaluating a caller path. */
int channel_control(unsigned char handle, unsigned char operation)
{
	kos_bind_block.path = 0u;
	kos_bind_block.length = 0u;
	kos_bind_block.flags = ((unsigned int)operation << 8) | handle;
	return kos_syscall(KOS_SYSCALL_BIND, &kos_bind_block);
}

/**
 *  Stage8-bit handle in shared low-data block and return raw carried error
 * or0.
 * @see user/sdk/include/kos/ipc.h for caller contract.
 */
int unbind(unsigned char handle)
{
	int result;

	kos_unbind_block.handle = handle;
	result = kos_syscall(KOS_SYSCALL_UNBIND, &kos_unbind_block);
	return result < 0 ? result : 0;
}

/**
 *  Require nonnull cookie/out, max_entries>0 and valid path.
 * @see user/sdk/include/kos/ipc.h for caller contract.
 */
int list(const char *path, unsigned int *cookie,
		struct kos_ns_entry *out, unsigned int max_entries)
{
	unsigned int length = src_path_len(path);
	unsigned int out_size;
	int result;

	if (length == 0xFFFFu || cookie == (unsigned int *)0 ||
	    out == (struct kos_ns_entry *)0 || max_entries == 0u) {
		return -KOS_EINVAL;
	}
	out_size = max_entries * (unsigned int)sizeof(struct kos_ns_entry);
	kos_ns_enum_block.path = (unsigned int)path;
	kos_ns_enum_block.length = length;
	kos_ns_enum_block.cookie = *cookie;
	kos_ns_enum_block.out = (unsigned int)out;
	kos_ns_enum_block.out_size = out_size;
	kos_ns_enum_block.count = 0u;
	result = kos_syscall(KOS_SYSCALL_NS_ENUM, &kos_ns_enum_block);
	if (result < 0) {
		return result;
	}
	*cookie = kos_ns_enum_block.cookie;
	return (int)kos_ns_enum_block.count;
}

/**
 *  Validate path1..127, invoke shared CHDIR block and return0 or negative
 * carried errno.
 * @see user/sdk/include/kos/ipc.h for caller contract.
 */
int chdir(const char *path)
{
	unsigned int length = src_path_len(path);
	int result;

	if (length == 0xFFFFu) {
		return -KOS_EINVAL;
	}
	kos_chdir_block.path = (unsigned int)path;
	kos_chdir_block.length = length;
	result = kos_syscall(KOS_SYSCALL_CHDIR, &kos_chdir_block);
	return result < 0 ? result : 0;
}

/**
 *  Require writable nonnull buffer with length>0; return copied canonical CWD
 * length excluding NUL or negative syscall result.
 * @see user/sdk/include/kos/ipc.h for caller contract.
 */
int getcwd(char *buffer, unsigned int length)
{
	if (buffer == (char *)0 || length == 0u) {
		return -KOS_EINVAL;
	}
	kos_getcwd_block.buffer = (unsigned int)buffer;
	kos_getcwd_block.length = (unsigned int)length;
	return kos_syscall(KOS_SYSCALL_GETCWD, &kos_getcwd_block);
}
