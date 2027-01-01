/*
 * KonaOS VFS part: channels and process namespace state.
 *
 * A bound object is a channel row of the channel-call core
 * (kernel/ipc/ipc_core.h): owner pid, endpoint, exclusive bit and object.
 * The row's tag is the handle the process names. Bind publishes a row,
 * release and the process-exit sweep retire it; the call itself never comes
 * here, because RST 20h validates the row in the fixed dispatcher. The table
 * belongs to one process. A loaned row retains its tag and last-user reference. The
 * owner's temporary value 40h + borrower denies calls through that tag
 * until the borrower retires or the lender exits.
 *
 * Allocation follows the core's row rules: the cursor starts after the row
 * last allocated and moves on allocation only, so an open/close loop walks
 * every row before it reuses one; each bind of a row takes the next
 * generation (1-7), so a stale handle aliases only after seven more binds
 * of its row by the same owner.
 *
 * VFS owns one CWD per process slot. Services owns origins. The kernel has
 * no slot and its CWD is the constant `/`. These bodies run with the checked
 * VFS selection. No function declares an automatic object larger than 32
 * bytes (the gate stack is shared and small).
 */

#include "kernel/event/event.h"
#include "kernel/syscall/service.h"
#include "kernel/vfs/vfs.h"
#include "kernel/ipc/ipc.h"
#include "kernel/memory/pages.h"
#include "kernel/syscall/diag.h"
#include "kos/syscall.h"
#include "hardware.h"
#include "kos/protocol.h"
#include "kos/errno.h"
#include "process.h"

#include "mod.h"

/* Distinct from processes (00h..1Fh), provider IDs (80h+) and free (FFh). */
#define LENT 0x40u

/* Transient spelling for normalization or GETCWD only. Never used as
 * authoritative state or retained across VFS calls. */
static char cwd_spelling[KOS_PATH_MAX];
extern uint16_t kos_syscall_args;

/**
 * Copy borrowed NUL-terminated src to dst, truncating at KOS_PATH_MAX-1 and
 * always terminating. Caller owns nonoverlapping storage; no normalization.
 */
static void vfs_path_copy(char *dst, const char *src)
{
	uint16_t i = 0;

	while (src[i] != '\0' && i + 1u < KOS_PATH_MAX) {
		dst[i] = src[i];
		++i;
	}
	dst[i] = '\0';
}

int vfs_channel_conflict(uint8_t endpoint, uint8_t object, uint8_t exclusive)
{
	return exclusive && (ipc_reference(endpoint, object, IPC_REF_CHECK) & 0x8000u)
		? -KOS_EBUSY : 0;
}

struct ipc_chan_row *vfs_channel_find(uint8_t pid, uint8_t handle)
{
	uint8_t index = (uint8_t)(handle & IPC_CH_ROW_MASK);

	if (pid >= PROCESS_TABLE_SIZE || index >= IPC_CH_ROWS || IPC_CHANNELS(pid)[index].tag != handle ||
	    IPC_CHANNELS(pid)[index].owner != pid) {
		return (struct ipc_chan_row *)0;
	}
	return &IPC_CHANNELS(pid)[index];
}

/**
 * Send one KOS_OP_RELEASE when the endpoint declares release. DE carries the
 * exclusive flag so a device restores what an exclusive holder changed.
 */
static int vfs_release_call(uint8_t endpoint, uint8_t object, uint8_t exclusive)
{
	struct kos_ipc_msg msg;

	if ((ipc_endpoint_flags(endpoint) & MOD_EP_RELEASE) == 0u) {
		return 0;
	}
	msg.op = KOS_OP_RELEASE;
	msg.object = object;
	msg.de = exclusive;
	msg.hl = 0u;
	msg.buffer = 0u;
	msg.word = 0u;
	return kos_ipc_call(endpoint, &msg);
}

void vfs_object_release(uint8_t endpoint, uint8_t object)
{
	vfs_release_call(endpoint, object, 0u);
}

void vfs_channel_withdraw(uint8_t pid, uint8_t handle)
{
	struct ipc_chan_row *row = &IPC_CHANNELS(pid)[handle & IPC_CH_ROW_MASK];
	input_release(pid, handle);
	ipc_reference(row->endpoint, row->object, IPC_REF_DROP);
	row->owner = IPC_CH_FREE;
}

/**
 * Implementation walkthrough:
 * 1. Retire the row and its counted claim. Keep its tag for reuse.
 * 2. Drop the event registrations keyed by (owner, handle); when there were
 *    any, tell the endpoint to unsubscribe the object (SUBSCRIBE, DE = 0),
 *    whether or not other rows still name it.
 * 3. Send RELEASE when the row held the object exclusively (DE = 1, the
 *    device restores what the holder changed) or when no other live row
 *    names the object (DE = 0, the last user is gone).
 */
int vfs_channel_release(struct ipc_chan_row *row, uint8_t preserve)
{
	uint8_t owner = row->owner;
	uint8_t endpoint = (uint8_t)(row->endpoint & IPC_CH_ENDPOINT_MASK);
	uint8_t exclusive = (uint8_t)((row->endpoint & IPC_CH_EXCLUSIVE) != 0u ? 1u : 0u);
	uint16_t remaining;

	/* Phase 1: the row goes; its tag stays for the next generation. */
	input_release(owner, row->tag);
	remaining = ipc_reference(row->endpoint, row->object, IPC_REF_DROP);
	row->owner = IPC_CH_FREE;
	/* A recycled generation must never revive a closed standard slot. */
	if (owner < PROCESS_TABLE_SIZE) {
		if (PROCESS(owner).standard[0] == row->tag) PROCESS(owner).standard[0] = 0u;
		if (PROCESS(owner).standard[1] == row->tag) PROCESS(owner).standard[1] = 0u;
	}
	/* Phase 2: subscriptions made through this handle. */
	if (kos_event_handle_release(owner, row->tag) != 0u &&
	    (ipc_endpoint_flags(endpoint) & MOD_EP_EVENTS) != 0u) {
		struct kos_ipc_msg msg;

		msg.op = KOS_OP_SUBSCRIBE;
		msg.object = row->object;
		msg.de = 0u;
		msg.hl = 0u;
		msg.buffer = 0u;
		msg.word = 0u;
		(void)kos_ipc_call(endpoint, &msg);
	}
	/* Phase 3: an exclusive hold ends, or the last row naming the object. */
	if (!exclusive && remaining) return 0;
	return vfs_release_call(endpoint, row->object, preserve ? KVIDEO_RELEASE_YIELD : exclusive);
}

const char *vfs_cwd_for(uint8_t pid)
{
	uint8_t page;
	if (pid >= PROCESS_TABLE_SIZE) return "/";
	page = process_namespace_open();
	vfs_path_copy(cwd_spelling, PROCESS_NS(pid));
	kos_map_data6(page);
	return cwd_spelling[0] ? (const char *)cwd_spelling : "/";
}

/**
 * Bind pid's standard channel slot (0 output, 1 input) to the parent's
 * standard object, or to the selected root publication at kernel launch.
 * Closed inherited slots and absent root publications stay zero.
 */
static int vfs_standard_handle(uint8_t pid, uint8_t parent_pid, uint8_t slot)
{
	struct ipc_chan_row *from = 0;
	uint8_t endpoint;
	uint8_t object;
	int handle;

	if (parent_pid < PROCESS_TABLE_SIZE) {
		uint8_t handle = PROCESS(parent_pid).standard[slot];
		if (process_start_flags & KOS_START_HANDLES) {
			const struct kos_start_args *options = (const struct kos_start_args *)kos_syscall_args;
			handle = slot ? options->input : options->output;
			if (!handle) return 0;
			from = vfs_channel_find(parent_pid, handle);
			if (!from || (from->endpoint & IPC_CH_EXCLUSIVE)) return -KOS_EBUSY;
			/* A second tag for the parent's live terminal is still
			 * the same transaction. Reject both aliases and a device
			 * whose operation set does not support the requested use. */
			{
				uint8_t i, kind;
				for (i = 0; i != 2; ++i) {
					uint8_t tag = PROCESS(parent_pid).standard[i];
					struct ipc_chan_row *std = &IPC_CHANNELS(parent_pid)[tag & IPC_CH_ROW_MASK];
					if (tag && std->tag == tag &&
					    (std->endpoint & IPC_CH_ENDPOINT_MASK) == from->endpoint &&
					    std->object == from->object) return -KOS_EBUSY;
				}
				if (!slot && from->endpoint == IPC_EP_ROMFS) return -KOS_EINVAL;
				kind = vfs_channel_type(from->endpoint, from->object);
				if (kind != KOS_TYPE_SERIAL && kind != KOS_TYPE_FILE &&
				    kind != (slot ? KOS_TYPE_INPUT : KOS_TYPE_VIDEO)) return -KOS_EINVAL;
			}
		} else {
			if (!(process_start_flags & KOS_START_FOREGROUND)) return 0;
			from = vfs_channel_find(parent_pid, handle);
			if (handle && !from) return -KOS_EBUSY;
		}
	}
	if (from != (const struct ipc_chan_row *)0) {
		endpoint = (uint8_t)(from->endpoint & IPC_CH_ENDPOINT_MASK);
		object = from->object;
	} else if (parent_pid < PROCESS_TABLE_SIZE) {
		return 0; /* Each closed standard slot stays absent. */
	} else {
#if defined(KOS_SERIAL_STDIO) && KOS_SERIAL_STDIO
		const struct vfs_ns_publication *pub = vfs_pub_find("/serial/0");
#else
		const struct vfs_ns_publication *pub =
			vfs_pub_find(slot ? "/input/keyboard" : "/video");
#endif

		if (pub == (const struct vfs_ns_publication *)0) {
			return 0;
		}
		endpoint = pub->number;
		object = pub->object;
	}
	handle = vfs_channel_bind(pid, endpoint, object, 0u);
	if (handle > 0) {
		PROCESS(pid).standard[slot] = (uint8_t)handle;
		if (from) from->owner = LENT + pid;
	}
	return handle < 0 ? handle : 0;
}

/**
 * Implementation walkthrough:
 * 1. Stage the borrowed spelling before switching CODE pairs. EXEC owns
 *    PATH slots A and uses the otherwise idle rename input slot for this copy.
 * 2. Refresh origin, including an empty one. Admission refusal has no effect.
 * 3. Inherit only on first start. Repeats keep CWD and standard bindings.
 */
int vfs_process_start(uint8_t pid, uint8_t parent_pid, uint8_t *std,
		      const char *origin)
{
	int result;

	if (pid >= PROCESS_TABLE_SIZE) return -KOS_EINVAL;
	/* Phase 1: consume the spelling while VFS is still visible. */
	if (origin) vfs_path_copy(VFS_WS_IN_B, origin);
	else VFS_WS_IN_B[0] = 0;
	/* Phase 2: fixed scratch survives the nested services visit. */
	result = kos_service_invoke(KOS_SERVICE_ORIGIN_SET, pid);
	if (result) return result;
	/* Phase 3: duplicate only requested compatible routes. A refusal
	 * rolls back already-bound rows through the loader release sweep. */
	{
		uint8_t page = process_namespace_open();
		char *cwd = PROCESS_NS(pid);
		if (!cwd[0]) {
			const char *base = parent_pid < PROCESS_TABLE_SIZE ? (const char *)PROCESS_NS(parent_pid) : "/";
			vfs_path_copy(cwd, base[0] ? base : "/");
			kos_map_data6(page);
			/* Rollback must identify the lender even before page allocation. */
			PROCESS(pid).parent = parent_pid;
			if (parent_pid < PROCESS_TABLE_SIZE)
				PROCESS(pid).parent_gen = PROCESS(parent_pid).generation;
			result = vfs_standard_handle(pid, parent_pid, 0u);
			if (!result) result = vfs_standard_handle(pid, parent_pid, 1u);
			if (result) return result;
		} else kos_map_data6(page);
	}
	std[0] = PROCESS(pid).standard[0];
	std[1] = PROCESS(pid).standard[1];
	return 0;
}

/**
 * Implementation walkthrough:
 * 1. Release every row the pid owns, standard ones included.
 * 2. Drop the pid's remaining event rows and its handler flag.
 * 3. Clear the CWD. The subsequent RT release visit clears service state.
 */
void vfs_process_exit(uint8_t pid)
{
	struct ipc_chan_row *row;
	uint8_t i, parent;
	if (pid >= PROCESS_TABLE_SIZE) return;
	process_load_close(pid);
	/* Restore loans only to this exact parent lifetime, including when
	 * a prepared child fails after its first successful lend. */
	parent = PROCESS(pid).parent;
	if (parent < PROCESS_TABLE_SIZE && PROCESS(parent).generation == PROCESS(pid).parent_gen) {
		row = IPC_CHANNELS(parent);
		for (i = 0; i < IPC_CH_ROWS; ++i, ++row)
			if (row->owner == LENT + pid) row->owner = parent;
	}
	/* A departing lender releases every row in its own slice, including
	 * any suspended tag. A child retains its separate counted reference. */
	row = IPC_CHANNELS(pid);
	for (i = 0; i < IPC_CH_ROWS; ++i, ++row) {
		if (row->owner == IPC_CH_FREE) continue;
		row->owner = pid;
		(void)vfs_channel_release(row, 0u);
	}
	/* Phase 2: events left by handle-less paths. */
	kos_event_process_exit(pid);
	/* Phase 3: the process's namespace state. */
	{
		uint8_t page = process_namespace_open();
		PROCESS(pid).standard[0] = PROCESS(pid).standard[1] = 0u;
		PROCESS_NS(pid)[0] = 0;
		kos_map_data6(page);
	}
}

int vfs_cwd_store(const char *norm)
{
	uint8_t pid = process_running_pid;
	uint8_t page;
	if (pid >= PROCESS_TABLE_SIZE) return -KOS_EINVAL;
	page = process_namespace_open();
	if (!PROCESS_NS(pid)[0]) {
		kos_map_data6(page);
		return -KOS_EINVAL;
	}
	vfs_path_copy(PROCESS_NS(pid), norm);
	kos_map_data6(page);
	return 0;
}
