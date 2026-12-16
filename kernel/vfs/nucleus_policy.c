/* Movable dispatch for synchronous namespace and VFS policy. */
#include "kernel/vfs/nucleus_policy.h"
#include "kernel/vfs/vfs.h"
#include "kernel/ipc/ipc_private.h"
#include "kernel/syscall/object.h"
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
					request->args_length, request->child);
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

		return process_prepare(request->path, request->parent, request->args,
					request->args_length, request->child);
	}
	case KOS_VFS_POLICY_PREPARE_USER:
		return prepare_user((const struct kos_vfs_prepare_request *)argument);
	case KOS_VFS_POLICY_RESOLVE: {
		const struct kos_vfs_resolve_request *request =
			(const struct kos_vfs_resolve_request *)argument;

		return vfs_ns_resolve(request->pid, request->handle, request->endpoint, request->object);
	}
	case KOS_VFS_POLICY_FILE: {
		const struct ipc_file_call *request = (const struct ipc_file_call *)argument;
		int16_t result;

		ipc_file_enter(request->endpoint);
		result = vfs_ns_file_dispatch(request->handle, request->object, request->frame);
		return ipc_file_leave(request->endpoint, request->frame, result);
	}
	default:
		kos_object_dispatch(selector, argument);
		return 0;
	}
}
