/* Fixed ingress to the movable VFS and object policy group. */
#ifndef KONAOS_VFS_NUCLEUS_POLICY_H
#define KONAOS_VFS_NUCLEUS_POLICY_H

#include "kos/types.h"

enum {
	KOS_VFS_POLICY_PUBLISH = 0xF7u,
	KOS_VFS_POLICY_PHASE = 0xF8u,
	KOS_VFS_POLICY_ENDPOINT,
	KOS_VFS_POLICY_PROCESS_EXIT,
	KOS_VFS_POLICY_PREPARE,
	KOS_VFS_POLICY_PREPARE_USER,
	KOS_VFS_POLICY_RESOLVE,
	KOS_VFS_POLICY_INIT,
	KOS_VFS_POLICY_FILE,
};

struct process_child;

/** Stable loader input/output borrowed until one VFS policy call returns. */
struct kos_vfs_prepare_request {
	struct process_child *child;
	const char *path;
	uint16_t path_length;
	uint16_t args;
	uint16_t args_length;
	uint8_t parent;
};

/** Borrowed namespace resolution input and stable result storage. */
struct kos_vfs_resolve_request {
	uint8_t pid;
	uint8_t handle;
	uint8_t *endpoint;
	uint8_t *object;
};

/**
 * Invoke VFS policy with the current system-bank foreground stack. Public
 * object selectors use the caller window. Private selectors take a phase
 * query, stable publication-name pointer or PID. CODE, SP and IFF are
 * restored before returning the body result or admission error.
 */
int kos_vfs_invoke(uint8_t selector, uint16_t argument);

#endif
