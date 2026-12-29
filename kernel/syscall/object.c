/*
 * KonaOS object and namespace syscall bodies.
 *
 * The VFS side of the object lifecycle (architecture 4.9, 4.10 and
 * 6.2): SYS_BIND, SYS_UNBIND, SYS_NS_ENUM, SYS_NS_OP, SYS_CHDIR and
 * SYS_GETCWD.  Each body validates its complete argument block, copies the
 * caller path into the shared VFS workspace path view, normalizes it
 * against the caller's CWD and hands the canonical absolute path to the VFS
 * root router (kernel/vfs/router.c).  The namespace enumeration writes
 * entries into the caller buffer window through the checked page-copy path.
 *
 * Bind returns a channel handle; calls on it go straight to the fixed
 * channel-call dispatcher (RST 20h, kernel/ipc/ipc_call.asm) and never
 * enter this family.  The provider calls these bodies make (OPEN,
 * ACQUIRE, RELEASE, the /fs namespace operations) are nucleus peer calls at
 * the outermost level, so the provider runs on the driver stack.
 *
 * Result conventions (docs/abi.md section 6): a successful number is
 * published in HL with carry clear; every refusal is a carried KOS_E* in
 * A.  The shared path rules are 1..127 non-NUL caller-window bytes for the
 * block's path fields and the 0100h-DFFFh buffer window for `out`.
 */

#include "kos/protocol.h"
#include "kos/object.h"
#include "kos/syscall.h"
#include "kos/errno.h"
#include "process.h"

#include "kernel/vfs/vfs.h"

#include "diag.h"
#include "object.h"

/**
 * Convert caller-supplied negative status to its positive low-byte
 * KOS_E* representation using unsigned subtraction. Not a container-error
 * classifier.
 */
static uint8_t object_errno_of(int result)
{
	/* -KOS_E* -> KOS_E* without an SDCC NEG. */
	return (uint8_t)(uint16_t)(0u - (uint16_t)result);
}

/**
 * Publish a negative VFS/provider result as carried KOS_E* through
 * object_errno_of; caller ensures result is negative.
 */
static void object_fail(int result)
{
	kos_syscall_error(object_errno_of(result));
}

/**
 * Copy 1..127 non-NUL bytes from validated caller buffer to out, append NUL.
 * out must hold length+1 stable system bytes and survive bank-copy
 * operations. Return zero, -KOS_EINVAL for length/range/embedded NUL or
 * -KOS_EFAULT if copy helper reports failure; partial output may remain on
 * refusal. Shared staging forbids reentry.
 *
 * Implementation walkthrough:
 * 1. Validate nonempty length and caller range before staging any path bytes.
 * 2. Copy bounded chunks, rejecting embedded NUL; refusal may leave partial
 * output.
 * 3. Terminate output only after every requested byte passes validation.
 */
int kos_object_copy_path(uint16_t addr, uint16_t length, char *out)
{
	uint16_t done = 0u;

	/* Phase 1: Validate nonempty length and caller range before staging any path
	 * bytes.
	 */
	if (length == 0 || length >= KOS_PATH_MAX) {
		return -KOS_EINVAL;
	}
	if (!kos_syscall_buffer_ok(addr, length)) {
		return -KOS_EINVAL;
	}
	/* Phase 2: Copy bounded chunks, rejecting embedded NUL; refusal may leave partial
	 * output.
	 */
	while (done < length) {
		uint16_t chunk = (uint16_t)(length - done);
		uint16_t i;

		if (chunk > KOS_SYSCALL_STAGE_SIZE) {
			chunk = KOS_SYSCALL_STAGE_SIZE;
		}
		if (kos_syscall_copy_from_caller((uint16_t)(addr + done),
					  chunk) != 0u) {
			return -KOS_EFAULT;
		}
		for (i = 0u; i < chunk; ++i) {
			char c = (char)kos_user_copy_staging[i];

			if (c == '\0') {
				return -KOS_EINVAL;
			}
			out[done + i] = c;
		}
		done = (uint16_t)(done + chunk);
	}
	/* Phase 3: Terminate output only after every requested byte passes validation. */
	out[length] = '\0';
	return 0;
}

/**
 * With VFS path workspace already held, copy caller path to VFS_WS_IN_A then
 * normalize against current pid CWD into VFS_WS_NORM_A. Return
 * copy/normalizer status unchanged; output is borrowed workspace storage
 * valid only within its held lifetime. No handle allocation.
 */
int object_normalize_path(uint16_t addr, uint16_t length)
{
	int result;

	result = kos_object_copy_path(addr, length, VFS_WS_IN_A);
	if (result != 0) {
		return result;
	}
	return vfs_path_normalize_at(VFS_WS_IN_A[0] == '/' ? "/" : vfs_cwd_for(process_current_pid()),
				     VFS_WS_IN_A, VFS_WS_NORM_A,
				     KOS_PATH_MAX);
}

/**
 * Validate block, hold path workspace through normalize and VFS bind, then
 * release it on either outcome. Publish error or owned handle; only
 * success writes returned type/reserved fields. VFS controls provider
 * binding/rollback.
 */
static void object_bind(uint16_t block)
{
	struct kos_bind_args *args = (struct kos_bind_args *)block;
	uint8_t type = 0u;
	int result;

	if (!kos_syscall_block_ok(block, sizeof(*args))) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	if (args->path == 0u && args->length == 0u) {
		result = vfs_channel_control(process_current_pid(), args->flags);
	} else {
		vfs_ws_enter(VFS_WS_VIEW_PATH);
		result = object_normalize_path(args->path, args->length);
		if (result == 0) {
			result = vfs_ns_bind(process_current_pid(), VFS_WS_NORM_A,
					     args->flags, &type);
		}
		vfs_ws_leave(VFS_WS_VIEW_PATH);
	}
	if (result < 0) {
		object_fail(result);
		return;
	}
	args->type = type;
	args->reserved = 0u;
	kos_syscall_success((uint16_t)result);
}

/**
 * Validate block and ask VFS to release current pid handle, publishing
 * error or zero. Provider close status/handle lifetime follow VFS; no caller
 * buffer copy or local allocation.
 */
static void object_unbind(uint16_t block)
{
	struct kos_unbind_args *args = (struct kos_unbind_args *)block;
	int result;

	if (!kos_syscall_block_ok(block, sizeof(*args))) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	result = vfs_ns_unbind(process_current_pid(), args->handle);
	if (result < 0) {
		object_fail(result);
		return;
	}
	/* The gate lends this caller's low page. Clear the SDK's live
	 * standard slots as well as the kernel's inheritance references. */
	if (*(uint8_t *)KOS_STARTUP_STDOUT == args->handle)
		*(uint8_t *)KOS_STARTUP_STDOUT = 0u;
	if (*(uint8_t *)KOS_STARTUP_STDIN == args->handle)
		*(uint8_t *)KOS_STARTUP_STDIN = 0u;
	kos_syscall_success(0);
}

/**
 * Validate block/output capacity, normalize path under workspace, release
 * path view, then enumerate through provider with caller page-zero identity
 * and actual caller mapping. Publish cookie/count only on success;
 * errors pass through. Output can be partially provider-written before
 * failure; normalized workspace storage is serialized nucleus state.
 */
static void object_ns_enum(uint16_t block)
{
	struct kos_ns_enum_args *args = (struct kos_ns_enum_args *)block;
	uint16_t cookie;
	uint16_t count = 0u;
	int result;

	if (!kos_syscall_block_ok(block, sizeof(*args)) ||
	    !kos_syscall_buffer_ok(args->out, args->out_size) ||
	    args->out_size < KOS_NS_ENTRY_SIZE) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	vfs_ws_enter(VFS_WS_VIEW_PATH);
	result = object_normalize_path(args->path, args->length);
	vfs_ws_leave(VFS_WS_VIEW_PATH);
	if (result != 0) {
		object_fail(result);
		return;
	}
	cookie = args->cookie;
	result = vfs_ns_enum(process_current_page0(),
			     VFS_WS_NORM_A, &cookie, args->out,
			     args->out_size, &count);
	if (result < 0) {
		object_fail(result);
		return;
	}
	args->cookie = cookie;
	args->count = count;
	kos_syscall_success(count);
}

/**
 * SYS_NS_OP: validate the block, normalize the path (and RENAME's second
 * path) against the caller's CWD, run the operation and, for STAT, copy the
 * 16-byte struct kfs_stat to the caller's path2 buffer. Success publishes 0;
 * every refusal is a carried errno and writes nothing to the caller.
 *
 * Implementation walkthrough:
 * 1. Validate the block, the operation and the STAT destination.
 * 2. Normalize both paths in the workspace path view and run the operation.
 * 3. Copy the STAT record out through the syscall staging.
 */
static void object_ns_op(uint16_t block)
{
	struct kos_ns_op_args *args = (struct kos_ns_op_args *)block;
	struct kfs_stat st;
	uint8_t op;
	int result;

	/* Phase 1: block, operation, destination. */
	if (!kos_syscall_block_ok(block, sizeof(*args)) || args->reserved != 0u ||
	    args->op < KFS_OP_MKDIR || args->op > KFS_OP_STAT ||
	    (args->op == KFS_OP_STAT &&
	     !kos_syscall_buffer_ok(args->path2, (uint16_t)sizeof(st)))) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	op = args->op;
	/* Phase 2: canonical paths, then the operation. */
	vfs_ws_enter(VFS_WS_VIEW_PATH);
	result = object_normalize_path(args->path, args->length);
	if (result == 0 && op == KFS_OP_RENAME) {
		result = kos_object_copy_path(args->path2, args->length2, VFS_WS_IN_B);
		if (result == 0) {
			result = vfs_path_normalize_at(VFS_WS_IN_B[0] == '/' ? "/" : vfs_cwd_for(process_current_pid()),
						       VFS_WS_IN_B, VFS_WS_NORM_B,
						       KOS_PATH_MAX);
		}
	}
	if (result == 0) {
		result = vfs_ns_op(op, VFS_WS_NORM_A,
				   op == KFS_OP_RENAME ? (const char *)VFS_WS_NORM_B
						       : (const char *)0, &st);
	}
	vfs_ws_leave(VFS_WS_VIEW_PATH);
	if (result < 0) {
		object_fail(result);
		return;
	}
	/* Phase 3: the STAT record. */
	if (op == KFS_OP_STAT) {
		uint8_t i;

		for (i = 0u; i < (uint8_t)sizeof(st); ++i) {
			kos_user_copy_staging[i] = ((const uint8_t *)&st)[i];
		}
		if (kos_syscall_copy_to_caller(args->path2, (uint16_t)sizeof(st)) != 0u) {
			kos_syscall_error(KOS_EFAULT);
			return;
		}
	}
	kos_syscall_success(0);
}

/**
 * Hold path workspace through normalize, provider directory check and CWD
 * store. Store only if provider confirms traversal; false directory result
 * becomes ENOTDIR. Release workspace before publishing result. No
 * directory handle is retained.
 */
static void object_chdir(uint16_t block)
{
	struct kos_chdir_args *args = (struct kos_chdir_args *)block;
	uint8_t ok = 0u;
	int result;

	if (!kos_syscall_block_ok(block, sizeof(*args))) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	vfs_ws_enter(VFS_WS_VIEW_PATH);
	result = object_normalize_path(args->path, args->length);
	if (result == 0) {
		result = vfs_ns_dir_check(VFS_WS_NORM_A, &ok);
		if (result == 0 && ok == 0u) {
			result = -KOS_ENOTDIR;
		}
	}
	if (result == 0) {
		result = vfs_cwd_store(VFS_WS_NORM_A);
	}
	vfs_ws_leave(VFS_WS_VIEW_PATH);
	if (result < 0) {
		object_fail(result);
		return;
	}
	kos_syscall_success(0);
}

/**
 * Validate output window/capacity including NUL, then copy borrowed current
 * CWD in staging-sized chunks. Return length excluding NUL, EINVAL or EFAULT
 * if helper reports failure. Partial caller output remains on late failure;
 * CWD/staging are serialized and no handle is bound.
 */
static void object_getcwd(uint16_t block)
{
	struct kos_getcwd_args *args = (struct kos_getcwd_args *)block;
	const char *cwd;
	uint16_t length = 0u;
	uint16_t done = 0u;

	if (!kos_syscall_block_ok(block, sizeof(*args)) ||
	    !kos_syscall_buffer_ok(args->buffer, args->length)) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	cwd = vfs_cwd_for(process_current_pid());
	while (cwd[length] != '\0') {
		++length;
	}
	if ((uint32_t)length + 1u > (uint32_t)args->length) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	while (done <= length) {
		uint16_t chunk = (uint16_t)(length + 1u - done);
		uint16_t i;

		if (chunk > KOS_SYSCALL_STAGE_SIZE) {
			chunk = KOS_SYSCALL_STAGE_SIZE;
		}
		for (i = 0u; i < chunk; ++i) {
			kos_user_copy_staging[i] =
				(uint8_t)cwd[done + i];
		}
		if (kos_syscall_copy_to_caller((uint16_t)(args->buffer + done),
					   chunk) != 0u) {
			kos_syscall_error(KOS_EFAULT);
			return;
		}
		done = (uint16_t)(done + chunk);
	}
	kos_syscall_success(length);
}

/**
 * Route six object/namespace numbers to one validating body with unchanged
 * raw block address. Unknown number publishes ENOSYS. The body owns argument
 * checks and cleanup; dispatcher itself acquires no resource or mapping.
 *
 * Implementation walkthrough:
 * 1. Select exactly one object/namespace body; no workspace or handle is acquired
 * by
 * routing.
 * 2. Forward raw block unchanged; each body validates and owns its
 * provider/workspace
 * lifetime.
 * 3. Publish ENOSYS for numbers outside the assigned family, preserving ordinary
 * gate
 * return.
 */
void kos_object_dispatch(uint8_t number, uint16_t block)
{
	/* Phase 1: Select exactly one object/namespace body; no workspace or handle is
	 * acquired by routing.
	 */
	switch (number) {
	/* Phase 2: Forward raw block unchanged; each body validates and owns its
	 * provider/workspace lifetime.
	 */
	case KOS_SYSCALL_BIND:
		object_bind(block);
		return;
	case KOS_SYSCALL_UNBIND:
		object_unbind(block);
		return;
	case KOS_SYSCALL_NS_ENUM:
		object_ns_enum(block);
		return;
	case KOS_SYSCALL_CHDIR:
		object_chdir(block);
		return;
	case KOS_SYSCALL_GETCWD:
		object_getcwd(block);
		return;
	case KOS_SYSCALL_NS_OP:
		object_ns_op(block);
		return;
	/* Phase 3: Publish ENOSYS for numbers outside the assigned family, preserving
	 * ordinary gate return.
	 */
	default:
		kos_syscall_error(KOS_ENOSYS);
		return;
	}
}
