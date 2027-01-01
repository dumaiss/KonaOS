/* Serialized loader ownership, process backing and terminal retirement. */
#include "kernel/syscall/service.h"
#include "process.h"
#include "kernel/ipc/ipc.h"
#include "kos/errno.h"
#include "kernel.h"
#include "kernel/vfs/vfs.h"
#include "kernel/vfs/nucleus_policy.h"
#include "kernel/syscall/xmem.h"
#include "kernel/memory/pages.h"
#include "kernel/memory/view.h"

#include "kernel/irq/irq_private.h"

#include "kernel/event/event.h"

extern void kos_map_data5(uint8_t page);
extern uint8_t sr_home[4];
extern uint8_t kos_proc_page0;
extern uint16_t kos_proc_entry, kos_proc_stack_top;

uint8_t process_namespace_page, process_start_flags, kos_view_page, ipc_refs_page;
/** Earliest retry in saturating process_age ticks. */
uint8_t process_limit;

/* One generation-bearing channel plus its live caller identity. Retain
 * the installed endpoint through release for a failed disable retry. */
uint8_t input_mouse_tag, input_mouse_owner, input_mouse_parked;
uint8_t input_work, input_delay, input_legacy, input_visited;
uint8_t input_mouse_endpoint;

/** Called only for a live ordinary mouse row belonging to this process. */
int input_claim(uint8_t tag, uint8_t endpoint)
{
	if (input_mouse_tag)
		return input_mouse_owner == process_running_pid + 1u && input_mouse_tag == tag ? 0 : -KOS_EBUSY;
	input_mouse_tag = tag;
	input_mouse_owner = process_running_pid + 1u;
	input_mouse_endpoint = endpoint;
	input_work = 2;
	process_forced = 1;
	return 0;
}

/** Exact row retirement precedes publishing the free slot. The running
 * pid is already detached during exit. Never transfer the claim. */
void input_release(uint8_t pid, uint8_t tag)
{
	if (!tag || tag != input_mouse_tag || input_mouse_owner != pid + 1u) return;
	input_mouse_tag = input_mouse_owner = input_mouse_parked = 0;
	input_work = 2;
	process_forced = 1;
}

/** One interruptible foreground visit from the detached selector. No
 * user frame, provider or mapping is live. A failed mask write leaves
 * short recovery debt even when the last mouse owner has departed. */
void input_visit(void)
{
	struct kos_ipc_msg msg;
	int16_t rc;
	msg.op = KMOUSE_OP_SERVICE;
	msg.object = 0;
	msg.de = input_work == 2;
	msg.hl = msg.buffer = msg.word = 0;
	input_work = 0;
	rc = kos_ipc_call(input_mouse_endpoint, &msg);
	/* The mouse reads move the interval afterwards (hid.c). */
	if (rc != 1) input_legacy = 0;
	else if (!input_legacy) input_legacy = INPUT_LEGACY_FAST;
	input_visited = rc < 0 ? 2 : 1;
}

/** Test only at a completed, masked return or detached idle boundary.
 * A route hint, subscription wake or expired retry admits policy. Passing
 * the same sample on avoids a second status read and a lost edge. */
uint8_t process_poll(void)
{
	uint8_t hint;
	if (!process_input) return kos_event_wake | input_work | input_visited;
	hint = input_sample(process_input);
	/* Rebase a long HID retry once if another reader encounters a fault. */
	return (hint & INPUT_READY) || input_work || input_visited ||
		kos_event_wake || process_age >= process_limit ||
		((hint & INPUT_SHORT) && (process_input & INPUT_LONG)) ?
		(hint | INPUT_RETRY) : 0;
}
static uint8_t free_head;

/** Borrow only the namespace window. The preserving IRQ mapper restores
 * the exact predecessor, including a mirror-before-OUT interruption. */
uint8_t process_namespace_open(void)
{
	uint8_t page = *(volatile uint8_t *)(KOS_DAT_SYSTEM + 6u);
	kos_map_data6(process_namespace_page);
	return page;
}

/** Allocate the four kernel-owned movable pages while boot IRQs are masked.
 * First bind DATA5 as the system predecessor. Clear all four pages, build the
 * slot list, then restore metadata before admitting any runtime provider. */
int process_init(void)
{
	uint8_t pages[4], old, i;
	if (kos_pages_alloc(KOS_PAGE_PID_NUCLEUS, 4u, pages)) return -KOS_ENOSPC;
	/* Phase 1: no data scopes exist at startup. */
	sr_home[2] = pages[0];
	kos_map_data5(pages[0]);
	process_namespace_page = pages[1];
	kos_view_page = pages[2];
	ipc_refs_page = pages[3];
	old = process_namespace_open();
	/* Phase 2: include all reserved fields, including the final byte. */
	__asm
	ld hl,#0xa000
	ld de,#0xa001
	ld bc,#0x3fff
	ld (hl),#0
	ldir
	__endasm;
	for (i = 2u; i < 4u; ++i) {
		kos_map_data6(pages[i]);
		__builtin_memset((void *)0xC000u, 0, KOS_DAT_PAGE_SIZE);
	}
	for (i = 0u; i < PROCESS_TABLE_SIZE; ++i) {
		uint8_t j;
		PROCESS(i).next = i + 1u;
		for (j = 0; j < IPC_CH_ROWS; ++j) {
			IPC_CHANNELS(i)[j].tag = j;
			IPC_CHANNELS(i)[j].owner = IPC_CH_FREE;
		}
	}
	PROCESS(PROCESS_TABLE_SIZE - 1u).next = PROCESS_NO_PROCESS;
	free_head = 0u;
	/* Phase 3: restore metadata and start with no active session. */
	kos_map_data6(old);
	process_running_pid = PROCESS_NO_PROCESS;
	process_clock = 0;
	process_forced = process_due = process_input = process_peers = 0;
	return 0;
}

/** Boot caller result. User results go directly to the waiting gate. */
uint16_t process_last_status;
/** Boot completion has a separate load outcome from its 16-bit status. */
uint8_t process_last_load_failed;
/**
 * Current pid, initialized to FFh sentinel; lifecycle clears it during
 * teardown and publishes parent/child before rebinding home pointers.
 */
uint8_t process_running_pid = PROCESS_NO_PROCESS;

/** Return a detached descriptor to the free list. Generation survives. */
void process_recycle(uint8_t pid)
{
	PROCESS(pid).state = PROCESS_FREE;
	PROCESS(pid).next = free_head;
	free_head = pid;
}

/** Claim and zero a private descriptor. The free link is consumed before
 * clearing it. No consumer can observe the new identity until publication. */
int process_slot_alloc(void)
{
	uint8_t pid = free_head, i = 0;
	struct process *p;
	uint32_t generation;
	if (pid >= PROCESS_TABLE_SIZE) return -KOS_ENOSPC;
	p = &PROCESS(pid);
	free_head = p->next;
	generation = p->generation + 1u;
	/* Retain local channel tags and cursor across PID recycling. */
	do { ((uint8_t *)p)[i] = 0; } while (++i < __builtin_offsetof(struct process, channels));
	for (i = __builtin_offsetof(struct process, load_base);
	     i < __builtin_offsetof(struct process, channel_cursor); ++i) ((uint8_t *)p)[i] = 0;
	p->generation = generation ? generation : 1u;
	p->parent = p->leader = PROCESS_NO_PROCESS;
	p->state = PROCESS_PREPARED;
	return pid;
}

/**
 * Release process views and objects under the same manager activation.
 * The release operation invalidates views before releasing backing.
 */
static void release_managed_state(uint8_t pid)
{
	struct kos_xmem_system_request request;

	request.op = KOS_XMEM_MANAGER_PROCESS_RELEASE;
	request.view = pid;
	if (kos_xmem_system_invoke(&request) != 0) {
		panic("process could not release mapped state");
	}
}

/**
 * Enforce the shared transition precondition before publishing a new
 * running process or abandoning the exiting one.
 */
static void process_require_system_home(void)
{
	if (kos_system_scopes_active() != 0u) {
		panic("process retained a system scope");
	}
}

/**
 * Roll back a valid prepared slot; out-of-range pid is ignored. Close VFS
 * state, invalidate activations/views before object pages, release RT
 * ownership and remaining pages, then mark FREE with invalid page0. No parent
 * continuation is resumed. Caller must not release the executing process
 * through this helper.
 *
 * Implementation walkthrough:
 * 1. Ignore invalid index before touching owner state.
 * 2. Close VFS, invalidate views/activations, then free objects, RT and remaining
 * pages.
 * 3. Publish reusable slot only after owned resources are released.
 */
static void process_retire(uint8_t pid)
{
	/* Phase 1: Ignore invalid index before touching owner state. */
	if (pid >= PROCESS_TABLE_SIZE) {
		return;
	}
	/* Phase 2: Close VFS, invalidate views/activations, then free objects, RT and
	 * remaining pages.
	 */
	if (kos_vfs_invoke(KOS_VFS_POLICY_PROCESS_EXIT, pid) != 0) {
		panic("process VFS release admission refused");
	}
	release_managed_state(pid);
	if (kos_service_invoke(KOS_SERVICE_RT_RELEASE_PROCESS, pid) != 0) {
		panic("process real-time release admission refused");
	}
	(void)kos_pages_release(pid);
}

/** Release a failed load before it can acquire queue membership. */
void process_slot_release(uint8_t pid)
{
	if (pid >= PROCESS_TABLE_SIZE) return;
	process_retire(pid);
	process_recycle(pid);
}

/**
 * Return the lifecycle-owned RUNNING identity or PROCESS_NO_PROCESS; no table
 * scan or validity check is performed.
 */
uint8_t process_current_pid(void)
{
	return process_running_pid;
}

/**
 * Return the current slot page-zero identity, or FFh when there is no valid
 * current pid. This is a physical page identity, not an aperture or complete
 * mapping.
 */
uint8_t process_current_page0(void)
{
	if (process_running_pid >= PROCESS_TABLE_SIZE) {
		return 0xFF; /* no RUNNING process */
	}
	return process_home[0];
}

/** Commit a prepared descriptor only after the loader's scopes close.
 * The policy service writes eligibility last. The boot caller alone retains
 * its C continuation, applications return through a completed RST gate. */
int process_launch(const struct process_child *child)
{
	int result;
	process_require_system_home();
	result = kos_service_invoke(KOS_SERVICE_PUBLISH, (uint16_t)child);
	if (result) {
		process_slot_release(child->pid);
		return result;
	}
	if (process_running_pid == PROCESS_NO_PROCESS) kos_process_boot();
	return 0;
}

/**
 * Kernel-launcher depth-zero composition of process_prepare and
 * process_launch. path is a borrowed NUL-terminated VFS path, absolute or
 * relative to root; path and status must be nonnull, readable/writable in
 * stable system storage. On success write the child exit status after
 * resumption and return EXE_EXEC_OK. Translate prepare errors to
 * EXE_EXEC_ERR_ROMFS/TYPE/NOSPACE/READ, preserving granular validation codes;
 * failed preparation does not write status. The caller's system windows
 * 3-4 (its CODE pair) are the same on return as on entry.
 *
 * Implementation walkthrough:
 * 1. Validate borrowed path/status pointers then prepare kernel-parent child.
 * 2. Translate preparation refusal without launching or writing status.
 * 3. Save the caller's CODE pair, run the child synchronously, map the pair
 * back and publish exit status after continuation restoration.
 */
int process_exec(const char *path, uint16_t *status)
{
	struct process_child child;
	struct kos_vfs_prepare_request request;
	uint16_t length = 0u;
	uint16_t code;
	int result;

	/* Phase 1: Validate borrowed path/status pointers then prepare kernel-parent
	 * child.
	 */
	if (path == (const char *)0 || status == (uint16_t *)0) {
		return EXE_EXEC_ERR_ARG;
	}
	if (kos_system_scopes_active() != 0u) {
		return EXE_EXEC_ERR_NOSPACE;
	}
	/* Copy the launcher spelling while its CODE/const backing is still visible. */
	vfs_ws_enter(VFS_WS_VIEW_PATH);
	do {
		if (length >= VFS_PATH_SLOT_SIZE) {
			vfs_ws_leave(VFS_WS_VIEW_PATH);
			return EXE_EXEC_ERR_ARG;
		}
		VFS_WS_IN_A[length] = path[length];
	} while (path[length++] != '\0');
	request.child = &child;
	request.path = VFS_WS_IN_A;
	request.parent = PROCESS_KERNEL_PARENT;
	request.args = 0u;
	request.args_length = 0u;
	request.bounded = 0u;
	process_start_flags = KOS_START_FOREGROUND;
	result = kos_vfs_invoke(KOS_VFS_POLICY_PREPARE, (uint16_t)&request);
	vfs_ws_leave(VFS_WS_VIEW_PATH);
	/* Phase 2: Translate preparation refusal without launching or writing status. */
	if (result != 0) {
		if (result == -KOS_ENOENT) {
			return EXE_EXEC_ERR_ROMFS;
		}
		if (result == -KOS_EISDIR || result == -KOS_ENOTDIR ||
		    result == -KOS_EINVAL) {
			return EXE_EXEC_ERR_TYPE;
		}
		if (result == -KOS_ENOSPC || result == -KOS_EBUSY) {
			return EXE_EXEC_ERR_NOSPACE;
		}
		if (result <= -0x20) {
			return result; /* granular EXE_EXEC_ERR_* */
		}
		return EXE_EXEC_ERR_READ; /* provider read error */
	}
	/* Phase 3: Run child synchronously and publish exit status after continuation
	 * restoration. The child, or a provider it called, may leave another
	 * CODE pair in system windows 3-4; the caller's pair is saved from the
	 * mirror and mapped back before returning to it.
	 */
	code = *(const volatile uint16_t *)(KOS_DAT_SYSTEM + 3u);
	result = process_launch(&child);
	kos_map_code(code);
	if (result) return EXE_EXEC_ERR_NOSPACE;
	if (process_last_load_failed) return EXE_EXEC_ERR_READ;
	*status = process_last_status;
	return EXE_EXEC_OK;
}

/**
 * Run one step from the admitted child. Never dispatch an ordinary request
 * as a load. No caller address or selector determines the destination.
 *
 * Implementation walkthrough:
 * 1. The gate lends page zero and switches to common SP before this check.
 * 2. Return only while the bootstrap remains intact. On any late fault
 *    retire normally, including release of the child-owned source.
 * 3. Once all scopes are closed, consume real entry operands under DI.
 *    The launch tail abandons the obsolete RST word and preserves tick debt.
 */
void process_load(void)
{
	uint8_t pid = process_running_pid;
	struct process *p = &PROCESS(pid);
	int result;

	/* Phase 1. The dispatcher has already published ENOSYS. */
	if (pid >= PROCESS_TABLE_SIZE || !p->load_owned) return;
	/* Phase 2. A terminal operation may already have overwritten the loop. */
	result = kos_vfs_invoke(PROCESS_LOAD_STEP, 0);
	if (!result) return;
	if (result < 0) {
		p->load_failed = 1;
		process_exit(0);
	}
	/* Phase 3. No view, FILE or gate return is retained by the program. */
	process_require_system_home();
	(void)irq_arch_lock();
	kos_proc_entry = p->load_entry;
	kos_proc_stack_top = p->load_stack;
	kos_process_load_finish();
}

/** Detach before releasing channels, views and pages. Policy keeps an
 * unreaped completion or recycles the slot. Never-run exclusive descendants
 * have no descendants of their own and use the same rollback operation.
 * Only the empty gate stack may resume another application or boot. */
void process_exit(uint16_t status)
{
	uint8_t pid = process_running_pid;
	int result;
	process_require_system_home();
	if (pid >= PROCESS_TABLE_SIZE) panic("exit without process");
	/* Phase 1: stop attributing IRQs to the retiring application. */
	kos_event_owner = 0u;
	process_running_pid = PROCESS_NO_PROCESS;
	PROCESS(pid).status = status;
	/* The raw RET trap entered under DI. The system mapping, gate SP
	 * and detached attribution are stable now. No caller will return,
	 * and an IRQ can service hardware but cannot dispatch a process. */
	irq_arch_unlock(1u);
	process_retire(pid);
	/* Phase 2: release held children outside the service CODE scope. */
	do {
		result = kos_service_invoke(KOS_SERVICE_FINISH, pid);
		if (result < 0) panic("invalid process retirement");
		if (result < PROCESS_TABLE_SIZE) process_slot_release((uint8_t)result);
	} while (result < PROCESS_TABLE_SIZE);
	/* Phase 3: no activation or provider stack crosses dispatch. */
	(void)irq_arch_lock();
	kos_process_resume(PROCESS_NO_PROCESS);
	for (;;) {}
}

/**
 * Raw entry-return trap target: delegate to process_exit with KOS_EFAULT,
 * or KOS_STATUS_KILLED for a process ended by KILL.
 * This path never returns and owns no independent cleanup algorithm.
 */
void process_abort(void)
{
	process_exit(PROCESS(process_running_pid).flags & PROCESS_FLAG_KILLED ?
		     KOS_STATUS_KILLED : KOS_EFAULT);
}

_Static_assert(IPC_EP_ROWS * 256u * sizeof(uint16_t) == KOS_DAT_PAGE_SIZE &&
	       IPC_CH_ROWS * IPC_CH_SIZE == sizeof(PROCESS(0).channels),
	       "one full-width reference page and one private channel slice");

/**
 * Account for one endpoint and its full provider object byte. Foreground
 * bind and release serialize these transactions. No service or IRQ borrows
 * the word pointer. The high bit tracks the independent exclusive claim,
 * the low bits count at most 32 * 16 live rows including suspended loans.
 * Return the updated word, restoring DATA6 before a provider can run.
 */
uint16_t ipc_reference(uint8_t endpoint, uint8_t object, uint8_t op)
{
	uint8_t old = *(volatile uint8_t *)(KOS_DAT_SYSTEM + 6u);
	uint16_t *word = (uint16_t *)0xC000u +
		((uint16_t)(endpoint & IPC_CH_ENDPOINT_MASK) << 8) + object;
	uint16_t value;
	kos_map_data6(ipc_refs_page);
	value = *word;
	if (op) {
		if (op == IPC_REF_ADD) ++value;
		else --value;
		if (endpoint & IPC_CH_EXCLUSIVE) value ^= 0x8000u;
		*word = value;
	}
	kos_map_data6(old);
	return value;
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
	uint8_t index;
	uint8_t left;
	uint8_t generation;

	if (pid >= PROCESS_TABLE_SIZE || endpoint >= IPC_EP_ROWS) return -KOS_EINVAL;
	index = PROCESS(pid).channel_cursor;
	/* Phase 1: the first free row at or after the cursor. */
	for (left = IPC_CH_ROWS; left != 0u; --left) {
		if (IPC_CHANNELS(pid)[index].owner == IPC_CH_FREE) {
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
	PROCESS(pid).channel_cursor = (uint8_t)(index + 1u == IPC_CH_ROWS ? 0u : index + 1u);
	row = &IPC_CHANNELS(pid)[index];
	generation = (uint8_t)((row->tag >> IPC_CH_GEN_SHIFT) + 1u);
	if (generation > 7u) {
		generation = 1u;
	}
	/* Phase 3: contents, then the owner. */
	row->tag = (uint8_t)((generation << IPC_CH_GEN_SHIFT) | index);
	row->endpoint = (uint8_t)((endpoint & IPC_CH_ENDPOINT_MASK) | exclusive);
	row->object = object;
	ipc_reference(row->endpoint, object, IPC_REF_ADD);
	row->owner = pid;
	return (int)row->tag;
}

