/* KonaOS Mk2 process lifecycle.
 *
 * Owns the fixed seven-entry process table and synchronous exec teardown.
 * Memory is owned through the page allocator; launch.asm saves the exact
 * parent continuation in common state. Failed loads release views, objects
 * and pages through process_slot_release before the slot is reused.
 * At most one process is RUNNING, with KOS_EXEC_MAX_DEPTH nested processes. */

#include "kernel/syscall/rt.h"
#include "process.h"
#include "kernel.h"
#include "kernel/vfs/vfs.h"
#include "kernel/syscall/xmem.h"
#include "kernel/memory/mk2/pages.h"
#include "kernel/memory/mk2/view.h"

/* Common-resident gates (kernel/process/launch.asm). */
void kos_process_launch(const struct kos_process_launch_req *req);
void kos_process_resume(const struct kos_process_resume_req *req);

struct process process_table[PROCESS_TABLE_SIZE];
uint16_t process_last_status;
uint8_t process_running_pid = PROCESS_NO_PROCESS;

/* Process memory is owned through kernel/memory/mk2/pages.c. */

/* Reserve the lowest free process slot for a load in progress. The page-0
 * identity remains invalid until its pages are allocated. */
int process_slot_alloc(void)
{
	uint8_t pid;

	for (pid = 0; pid < PROCESS_TABLE_SIZE; ++pid) {
		if (process_table[pid].state == PROCESS_FREE) {
			process_table[pid].state = PROCESS_SUSPENDED;
			process_table[pid].bank = PROCESS_NO_PROCESS;
			process_table[pid].parent = PROCESS_KERNEL_PARENT;
			process_table[pid].flags = 0;
			return (int)pid;
		}
	}
	return -KOS_ENOSPC;
}

void process_slot_release(uint8_t pid)
{
	if (pid >= PROCESS_TABLE_SIZE) {
		return;
	}
	/* Failed-load rollback also discards the child's filesystem state
	 * (descriptors and CWD) and any extended-memory objects already
	 * allocated for it.  Idempotent.  On Mk2 its views go first (a
	 * CODE segment's view names the segment's object), then its objects
	 * and its pages. */
	vfs_process_exit(pid);
	kos_view_release_process(pid);
	kos_xmem_release_process(pid);
	kos_rt_release_process(pid);
	(void)kos_pages_release(pid);
	process_table[pid].state = PROCESS_FREE;
	process_table[pid].bank = PROCESS_NO_PROCESS;
}

uint8_t process_active_count(void)
{
	uint8_t i;
	uint8_t count = 0;

	for (i = 0; i < PROCESS_TABLE_SIZE; ++i) {
		if (process_table[i].state != PROCESS_FREE) {
			++count;
		}
	}
	return count;
}


uint8_t process_current_pid(void)
{
	return process_running_pid;
}

uint8_t process_current_bank(void)
{
	if (process_running_pid >= PROCESS_TABLE_SIZE) {
		return 0xFF; /* no RUNNING process */
	}
	return process_table[process_running_pid].bank;
}

/* Mark the loaded child RUNNING, suspend the launcher, and enter it
 * through the common gate.  Returns only after the child exited and the
 * launcher context was restored exactly. */
void process_launch(const struct process_child *child)
{
	struct kos_process_launch_req req;
	uint8_t index = (uint8_t)(process_active_count() - 1u);

	/* The parent keeps its exact mapping, zones included (the gate keeps
	 * its DAT block per depth); the child runs on its own image with no
	 * zone shown.  The launch gate loads the image unless the bank holds
	 * it. */
	kos_dat_running = kos_dat_images[child->pid];
	/* The launching process (when any) is suspended at this depth; the
	 * continuation index is its depth.  The kernel launcher runs at
	 * depth 0 on the boot stack and needs no gate frame. */
	if (process_running_pid < PROCESS_TABLE_SIZE) {
		process_table[process_running_pid].state = PROCESS_SUSPENDED;
	}
	process_table[child->pid].state = PROCESS_RUNNING;
	process_running_pid = child->pid;
	kos_view_home();

	req.bank = child->bank;
	req.entry = child->entry;
	req.index = index;
	req.stack_top = child->stack_top;
	/* Suspension point.  Everything the launcher can still need is either
	 * its own stack frame on the common gate stack (which the gate saves
	 * per depth) or common state: the child's SYS_EXEC path went through
	 * the common path scratch, process_prepare() returned its loader and
	 * provider state to the callers, the executable source is closed and
	 * no borrowed VFS workspace view outlives the call.  The child is
	 * free to reuse all of it; restoring the saved frame restores only
	 * the launcher's own continuation. */
	kos_process_launch(&req);
}

/* Kernel-launcher convenience wrapper: prepare a depth-0 child, then run
 * it.  The child/parent linkage, the loader path and the exit path are
 * shared with SYS_EXEC; only the returned error space differs (the
 * EXE_EXEC_ERR_* codes, which the boot launcher and its acceptance tests
 * report). */
int process_exec(const char *path, uint16_t *status)
{
	struct process_child child;
	int result;

	if (path == (const char *)0 || status == (uint16_t *)0) {
		return EXE_EXEC_ERR_ARG;
	}
	result = process_prepare(path, PROCESS_KERNEL_PARENT, 0, 0, &child);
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
	process_launch(&child);
	*status = process_last_status;
	return EXE_EXEC_OK;
}

/* Teardown: release the running child's resources, then resume the
 * suspended parent through the common gate.  Never returns to its caller
 * (the caller runs on a stack that is abandoned with the child).  The
 * child's status becomes the resumed SYS_EXEC's result; a kernel-parent
 * child resumes the boot launcher instead. */
void process_exit(uint16_t status)
{
	struct kos_process_resume_req req;
	uint8_t pid = process_running_pid;
	uint8_t parent;

	process_last_status = status;
	if (pid >= PROCESS_TABLE_SIZE) {
		panic("process exit without a running process");
	}
	parent = process_table[pid].parent;
	process_table[pid].state = PROCESS_FREE;
	process_running_pid = PROCESS_NO_PROCESS;
	/* Close every descriptor the pid owned (with close semantics) and
	 * release its CWD slot before the parent resumes; then release its
	 * extended-memory objects (4.10/4.8: exit frees every object
	 * after the handles are unbound). */
	vfs_process_exit(pid);
	/* Every view the child owned is free again before its objects (a
	 * later process on its pid cannot open its view ids). */
	kos_view_release_process(pid);
	kos_xmem_release_process(pid);
	kos_rt_release_process(pid);
	/* Its pages are free and the working bank's identity is dropped:
	 * the child's image row is reused by the next child, so a cached
	 * copy of it is never trusted.  The parent's image is the running
	 * one again. */
	(void)kos_pages_release(pid);
	kos_dat_cache_drop();
	kos_dat_running = (parent < PROCESS_TABLE_SIZE)
		? kos_dat_images[parent] : (uint8_t *)0;
	/* After the child is released the active count is the parent's
	 * depth, which is also the continuation index saved at its launch. */
	req.status = status;
	req.index = process_active_count();
	if (parent < PROCESS_TABLE_SIZE) {
		process_table[parent].state = PROCESS_RUNNING;
		process_running_pid = parent;
	}
	kos_view_home();
	kos_process_resume(&req);
	for (;;) {
		/* kos_process_resume never returns. */
	}
}

/* Common return trap continuation: a process entry returned without
 * calling SYS_EXIT.  The child is torn down with KOS_EFAULT; all other
 * exit rules are unchanged. */
void process_abort(void)
{
	process_exit(KOS_EFAULT);
}
