/*
 * KonaOS VFS part: channels and process namespace state.
 *
 * A bound object is a channel row of the channel-call core
 * (kernel/ipc/ipc_core.h): owner pid, endpoint, exclusive bit and object.
 * The row's tag is the handle the process names. Bind publishes a row,
 * release and the process-exit sweep retire it; the call itself never comes
 * here, because RST 20h validates the row in the fixed dispatcher. The table
 * is global, not per-process: KonaOS is single-tasking, so a suspended
 * parent's rows stay published while its child runs, and the owner compare
 * keeps the child out of them.
 *
 * Allocation follows the core's row rules: the cursor starts after the row
 * last allocated and moves on allocation only, so an open/close loop walks
 * every row before it reuses one; each bind of a row takes the next
 * generation (1-7), so a stale handle aliases only after seven more binds
 * of its row by the same owner.
 *
 * Namespace slots hold one CWD and one immutable file-origin path each.
 * The KOS_EXEC_MAX_DEPTH slots belong to processes from start to exit.
 * The kernel launcher has
 * no slot and its CWD is the constant `/`. These bodies run with the checked
 * VFS selection. No function declares an automatic object larger than 32
 * bytes (the gate stack is shared and small).
 */

#include "kernel/event/event.h"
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

/** The row after the last one allocated: where the next bind starts. */
static uint8_t vfs_chan_cursor;

/** Each process's standard output and input handles (0 = none). */
static uint8_t vfs_std[PROCESS_TABLE_SIZE][2];

/**
 * Per-process CWD pool owner IDs; VFS_CWD_FREE marks free. Lifetime is
 * process start/exit; there is no kernel launcher row.
 */
#define VFS_CWD_FREE 0xFFu
static uint8_t vfs_cwd_owner[KOS_EXEC_MAX_DEPTH];
static char vfs_cwd_path[KOS_EXEC_MAX_DEPTH][KOS_PATH_MAX];
/** Immutable origin within each live CWD owner slot. Empty means no file. */
static char vfs_origin_path[KOS_EXEC_MAX_DEPTH][KOS_PATH_MAX];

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

void vfs_channels_init(void)
{
	uint8_t i;

	vfs_chan_cursor = 0u;
	for (i = 0; i < PROCESS_TABLE_SIZE; ++i) {
		vfs_std[i][0] = 0u;
		vfs_std[i][1] = 0u;
	}
	for (i = 0; i < KOS_EXEC_MAX_DEPTH; ++i) {
		vfs_cwd_owner[i] = VFS_CWD_FREE;
		vfs_cwd_path[i][0] = '\0';
		vfs_origin_path[i][0] = '\0';
	}
}

/**
 * Implementation walkthrough:
 * 1. Scan from the cursor, wrapping, for a free row.
 * 2. Move the cursor past it and take the next generation, 1-7.
 * 3. Publish endpoint and object before the owner: a row is live only once
 *    its owner is a pid.
 */
int vfs_channel_bind(uint8_t pid, uint8_t endpoint, uint8_t object,
		     uint8_t exclusive)
{
	struct ipc_chan_row *row;
	uint8_t index = vfs_chan_cursor;
	uint8_t left;
	uint8_t generation;

	/* Phase 1: the first free row at or after the cursor. */
	for (left = IPC_CH_ROWS; left != 0u; --left) {
		if (ipc_chan[index].owner == IPC_CH_FREE) {
			break;
		}
		if (++index == IPC_CH_ROWS) {
			index = 0u;
		}
	}
	if (left == 0u) {
		return -KOS_EMFILE;
	}
	/* Phase 2: cursor and generation. */
	vfs_chan_cursor = (uint8_t)(index + 1u == IPC_CH_ROWS ? 0u : index + 1u);
	row = &ipc_chan[index];
	generation = (uint8_t)((row->tag >> IPC_CH_GEN_SHIFT) + 1u);
	if (generation > 7u) {
		generation = 1u;
	}
	/* Phase 3: contents, then the owner. */
	row->tag = (uint8_t)((generation << IPC_CH_GEN_SHIFT) | index);
	row->endpoint = (uint8_t)((endpoint & IPC_CH_ENDPOINT_MASK) | exclusive);
	row->object = object;
	row->owner = pid;
	return (int)row->tag;
}

int vfs_channel_conflict(uint8_t endpoint, uint8_t object, uint8_t exclusive)
{
	const struct ipc_chan_row *row = ipc_chan;
	uint8_t i;

	for (i = 0; i < IPC_CH_ROWS; ++i, ++row) {
		if (row->owner != IPC_CH_FREE &&
		    (row->endpoint & IPC_CH_ENDPOINT_MASK) == endpoint &&
		    row->object == object &&
		    exclusive != 0u && (row->endpoint & IPC_CH_EXCLUSIVE) != 0u) {
			return -KOS_EBUSY;
		}
	}
	return 0;
}

struct ipc_chan_row *vfs_channel_find(uint8_t pid, uint8_t handle)
{
	uint8_t index = (uint8_t)(handle & IPC_CH_ROW_MASK);

	if (index >= IPC_CH_ROWS || ipc_chan[index].tag != handle ||
	    ipc_chan[index].owner != pid || pid == IPC_CH_FREE) {
		return (struct ipc_chan_row *)0;
	}
	return &ipc_chan[index];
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

void vfs_channel_withdraw(uint8_t handle)
{
	ipc_chan[handle & IPC_CH_ROW_MASK].owner = IPC_CH_FREE;
}

/**
 * Implementation walkthrough:
 * 1. Free the row first, so the scan below does not count it; keep the tag.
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
	const struct ipc_chan_row *other = ipc_chan;
	uint8_t i;

	/* Phase 1: the row goes; its tag stays for the next generation. */
	row->owner = IPC_CH_FREE;
	/* A recycled generation must never revive a closed standard slot. */
	if (owner < PROCESS_TABLE_SIZE) {
		if (vfs_std[owner][0] == row->tag) vfs_std[owner][0] = 0u;
		if (vfs_std[owner][1] == row->tag) vfs_std[owner][1] = 0u;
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
	if (exclusive == 0u) {
		for (i = 0; i < IPC_CH_ROWS; ++i, ++other) {
			if (other->owner != IPC_CH_FREE &&
			    (other->endpoint & IPC_CH_ENDPOINT_MASK) == endpoint &&
			    other->object == row->object) {
				return 0;
			}
		}
	}
	return vfs_release_call(endpoint, row->object, preserve ? KVIDEO_RELEASE_YIELD : exclusive);
}

const char *vfs_cwd_for(uint8_t pid)
{
	uint8_t i;

	if (pid != PROCESS_NO_PROCESS) {
		for (i = 0; i < KOS_EXEC_MAX_DEPTH; ++i) {
			if (vfs_cwd_owner[i] == pid) {
				return vfs_cwd_path[i];
			}
		}
	}
	return "/";
}

/**
 * Bind pid's standard channel slot (0 output, 1 input) to the parent's
 * standard object, or to the selected root publication at kernel launch.
 * Closed inherited slots and absent root publications stay zero.
 */
static void vfs_standard_handle(uint8_t pid, uint8_t parent_pid, uint8_t slot)
{
	const struct ipc_chan_row *from = (const struct ipc_chan_row *)0;
	uint8_t endpoint;
	uint8_t object;
	int handle;

	if (parent_pid < PROCESS_TABLE_SIZE) {
		from = vfs_channel_find(parent_pid, vfs_std[parent_pid][slot]);
	}
	if (from != (const struct ipc_chan_row *)0) {
		endpoint = (uint8_t)(from->endpoint & IPC_CH_ENDPOINT_MASK);
		object = from->object;
	} else if (parent_pid < PROCESS_TABLE_SIZE) {
		return; /* Each closed standard slot stays absent. */
	} else {
#if defined(KOS_SERIAL_STDIO) && KOS_SERIAL_STDIO
		const struct vfs_ns_publication *pub = vfs_pub_find("/serial/0");
#else
		const struct vfs_ns_publication *pub =
			vfs_pub_find(slot ? "/input/keyboard" : "/video");
#endif

		if (pub == (const struct vfs_ns_publication *)0) {
			return;
		}
		endpoint = pub->number;
		object = pub->object;
	}
	handle = vfs_channel_bind(pid, endpoint, object, 0u);
	if (handle > 0) {
		vfs_std[pid][slot] = (uint8_t)handle;
	}
}

/**
 * Implementation walkthrough:
 * 1. A slot already owned by the pid is a repeat start: keep it.
 * 2. Take a slot with the parent's CWD and the child's immutable origin.
 * 3. Bind the two standard channels and report them.
 */
int vfs_process_start(uint8_t pid, uint8_t parent_pid, uint8_t *std,
		      const char *origin)
{
	uint8_t i;
	uint8_t slot = VFS_CWD_FREE;

	if (pid >= PROCESS_TABLE_SIZE) {
		return -KOS_EINVAL;
	}
	/* Phase 1: a repeat start keeps the existing state. */
	for (i = 0; i < KOS_EXEC_MAX_DEPTH; ++i) {
		if (vfs_cwd_owner[i] == pid) {
			std[0] = vfs_std[pid][0];
			std[1] = vfs_std[pid][1];
			return 0;
		}
		if (vfs_cwd_owner[i] == VFS_CWD_FREE && slot == VFS_CWD_FREE) {
			slot = i;
		}
	}
	/* Phase 2: the CWD slot. */
	if (slot == VFS_CWD_FREE) {
		return -KOS_ENOSPC;
	}
	vfs_cwd_owner[slot] = pid;
	vfs_path_copy(vfs_cwd_path[slot], vfs_cwd_for(parent_pid));
	if (origin != 0) vfs_path_copy(vfs_origin_path[slot], origin);
	/* Phase 3: standard output, then standard input. */
	vfs_std[pid][0] = 0u;
	vfs_std[pid][1] = 0u;
	vfs_standard_handle(pid, parent_pid, 0u);
	vfs_standard_handle(pid, parent_pid, 1u);
	std[0] = vfs_std[pid][0];
	std[1] = vfs_std[pid][1];
	return 0;
}

/**
 * Implementation walkthrough:
 * 1. Release every row the pid owns, standard ones included.
 * 2. Drop the pid's remaining event rows and its handler flag.
 * 3. Release the CWD and origin slot last.
 */
void vfs_process_exit(uint8_t pid)
{
	struct ipc_chan_row *row = ipc_chan;
	uint8_t i;

	/* Phase 1: the pid's channels. */
	for (i = 0; i < IPC_CH_ROWS; ++i, ++row) {
		if (row->owner == pid) {
			(void)vfs_channel_release(row, 0u);
		}
	}
	/* Phase 2: events left by handle-less paths. */
	kos_event_process_exit(pid);
	/* Phase 3: the process's namespace state. */
	if (pid < PROCESS_TABLE_SIZE) {
		vfs_std[pid][0] = 0u;
		vfs_std[pid][1] = 0u;
	}
	for (i = 0; i < KOS_EXEC_MAX_DEPTH; ++i) {
		if (vfs_cwd_owner[i] == pid) {
			vfs_cwd_owner[i] = VFS_CWD_FREE;
			vfs_cwd_path[i][0] = '\0';
			vfs_origin_path[i][0] = '\0';
		}
	}
}

int vfs_cwd_store(const char *norm)
{
	uint8_t i;

	for (i = 0; i < KOS_EXEC_MAX_DEPTH; ++i) {
		if (vfs_cwd_owner[i] == process_running_pid) {
			vfs_path_copy(vfs_cwd_path[i], norm);
			return 0;
		}
	}
	return -KOS_EINVAL; /* no CWD slot: chdir from an unowned context */
}

/**
 * Read the current owner's immutable origin. The VFS window remains visible
 * during the preserving copy to the saved caller map.
 *
 * Implementation walkthrough:
 * 1. Stage dimensions from the valid low-window record, then find the live
 *    owner. Kernel instance or a program without a source has no origin.
 * 2. Check space for the complete path and the backing for both ends before
 *    writing either page. The at most 128-byte span crosses at most one edge.
 * 3. Copy with the saved working map, while the origin stays in VFS data.
 */
int vfs_origin_query(uint16_t block)
{
	const struct kos_exec_origin_args *args = (const struct kos_exec_origin_args *)block;
	const uint8_t *map = kos_caller_map();
	const char *origin;
	uint16_t buffer, capacity;
	uint8_t slot, length = 0u;

	if (!kos_syscall_block_ok(block, sizeof(*args))) return -KOS_EINVAL;
	buffer = args->buffer;
	capacity = args->capacity;
	if (capacity == 0u || !kos_syscall_buffer_ok(buffer, capacity)) return -KOS_EINVAL;
	if (process_running_pid >= PROCESS_TABLE_SIZE) return -KOS_ENOENT;
	for (slot = 0u; slot < KOS_EXEC_MAX_DEPTH; ++slot) {
		if (vfs_cwd_owner[slot] == process_running_pid) break;
	}
	if (slot == KOS_EXEC_MAX_DEPTH) return -KOS_ENOENT;
	origin = vfs_origin_path[slot];
	while (origin[length] != '\0') ++length;
	if (length == 0u) return -KOS_ENOENT;
	if (length >= capacity) return -KOS_EINVAL;
	if (map[buffer >> 13] < KOS_DAT_SRAM_FIRST ||
	    map[(buffer + length) >> 13] < KOS_DAT_SRAM_FIRST) return -KOS_EFAULT;
	kos_driver_copy(0, (uint16_t)origin, map, buffer, (uint16_t)length + 1u);
	return length;
}
