/* Movable dispatch for synchronous namespace and VFS policy. */
#include "kernel/vfs/nucleus_policy.h"
#include "kernel/vfs/vfs.h"
#include "kernel/syscall/object.h"
#include "kos/syscall.h"
#include "process.h"

/**
 * For a caller buffer, hold path workspace through normalization and loading.
 * The child description lives on the caller's stable stack. End the workspace
 * and CODE lifetimes before the fixed caller may start the child.
 */
static int prepare_user(const struct kos_vfs_prepare_request *request)
{
	int result;

	vfs_ws_enter(VFS_WS_VIEW_PATH);
	result = object_normalize_path((uint16_t)request->path, request->path_length);
	if (result == 0) {
		result = process_prepare(VFS_WS_NORM_A, request->parent, request->args,
					request->args_length, request->child,
					request->bounded ? &request->extent : 0);
	}
	vfs_ws_leave(VFS_WS_VIEW_PATH);
	return result;
}

#include "mod.h"

/** Route one synchronous operation while the VFS CODE/DATA pair is visible. */
int kos_vfs_dispatch(uint8_t selector, uint16_t argument)
{
	switch (selector) {
	case KOS_VFS_POLICY_PUBLISH: {
		const struct mod_publication *publication = (const struct mod_publication *)argument;

		return vfs_ns_install_publication(publication->name, publication->type,
						  publication->number, publication->object);
	}
	case KOS_VFS_POLICY_INIT:
		return vfs_init();
	case KOS_VFS_POLICY_PHASE:
		return vfs_phase();
	case KOS_VFS_POLICY_ENDPOINT:
		return vfs_ns_publication_endpoint((const char *)argument);
	case KOS_VFS_POLICY_PROCESS_EXIT:
		vfs_process_exit((uint8_t)argument);
		return 0;
	case KOS_VFS_POLICY_PREPARE: {
		const struct kos_vfs_prepare_request *request =
			(const struct kos_vfs_prepare_request *)argument;

		const char *root = vfs_cwd_for(PROCESS_KERNEL_PARENT);
		int result;

		/* The root launcher holds PATH from staging until we return. */
		result = vfs_path_normalize_at(root, request->path, VFS_WS_NORM_A,
					       KOS_PATH_MAX);
		if (result != 0) return result;
		return process_prepare(VFS_WS_NORM_A, request->parent, request->args,
					request->args_length, request->child, 0);
	}
	case KOS_VFS_POLICY_PREPARE_USER:
		return prepare_user((const struct kos_vfs_prepare_request *)argument);
	case KOS_SYSCALL_EXEC_ORIGIN:
		return vfs_origin_query(argument);
	default:
		kos_object_dispatch(selector, argument);
		return 0;
	}
}
