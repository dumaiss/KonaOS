/* Zephyr-80 processes image: the kernel side (test-only;
 * tests/test_processes.py).
 *
 * The role of kernel/main.c and kernel/syscall.c for the image: the
 * kernel launcher, a syscall dispatcher for EXIT, EXEC, EVENT_RETURN and
 * the extended-memory family, the dispatcher's result and window
 * helpers, and empty hooks for the subsystems the image does not build
 * (the VFS, IPC, the real-time interrupt).  The process lifecycle, the
 * page loader, the page allocator, the extended-memory bodies and the
 * event syscalls are the kernel's own sources built for; the tests
 * write a subscription row into the event table themselves (NOTIFY
 * needs a driver).
 *
 * EXEC keeps the ABI block {path, length, args, args_length}; the path is
 * not read.  The image has one program (process_test_program, in ROM), which
 * process_prepare_program() loads, unless a test has put an EXE container
 * in the store below: then EXEC runs the container loader,
 * process_prepare(), whose one FILE is that container.  The store is SRAM
 * pages the test fills and reserves; the FILE requests (META, SEEK, READ)
 * stand in for a filesystem endpoint's (kos_ipc_call and, for READ,
 * kos_ipc_call_pages: a read lands straight in the slot image's pages),
 * and a test can make the n-th request fail or return short, refuse the
 * child's CWD slot, and read back the objects open and the CWD slots held.
 * Not modelled: the namespace (any path names the store), ROMFS EXE
 * entries and channel rows (none is live, so NOTIFY refuses).
 */

#include "kos/syscall.h"
#include "kos/errno.h"
#include "kos/object.h"
#include "kos/protocol.h"
#include "kos/xmem.h"
#include "kos/seg.h"
#include "process.h"
#include "kernel.h"
#include "kernel/syscall/diag.h"
#include "kernel/syscall/service.h"
#include "kernel/syscall/xmem.h"
#include "kernel/romfs/placement.h"
#include "kernel/memory/pages.h"
#include "kernel/vfs/nucleus_policy.h"
#include "kernel/vfs/vfs.h"
#include "kernel/ipc/ipc.h"
#include "kernel/ipc/ipc_core.h"
#include "kernel/event/event.h"
#include "romfs.h"

extern const struct process_program process_test_program;
extern const uint8_t process_test_nucleus[];

/* The dispatcher boundary's state (kernel/syscall/entry.asm). */
uint8_t kos_syscall_number;
uint16_t kos_syscall_args;
uint8_t kos_syscall_result_a;
uint8_t kos_syscall_result_c;
uint16_t kos_syscall_result_hl;

/* The kernel launcher's record: the depth-1 program's exit status. */
uint16_t process_test_launcher_status;
uint8_t process_test_launcher_error;

void kos_syscall_success(uint16_t result)
{
	kos_syscall_result_hl = result;
	kos_syscall_result_a = 0;
	kos_syscall_result_c = 0;
}

void kos_syscall_error(uint8_t err)
{
	kos_syscall_result_hl = 0;
	kos_syscall_result_a = err;
	kos_syscall_result_c = 1;
}

uint8_t kos_syscall_block_ok(uint16_t addr, uint16_t len)
{
	if (addr < KOS_SYSCALL_WINDOW_BASE ||
	    addr >= KOS_SYSCALL_WINDOW_END) {
		return 0;
	}
	return len <= (uint16_t)(KOS_SYSCALL_WINDOW_END - addr);
}

/* The buffer window: 0100h-DFFFh with no wrap.  A buffer is resolved
 * page by page through the caller's mapping, so it may cross a zone's
 * edges. */
uint8_t kos_syscall_buffer_ok(uint16_t addr, uint16_t len)
{
	if (addr < KOS_USER_BUFFER_BASE || addr >= KOS_USER_BUFFER_END) {
		return 0;
	}
	return len <= (uint16_t)(KOS_USER_BUFFER_END - addr);
}

/* The container store and the FILE's fault injection (tests). */
uint8_t process_test_store_pages[16];  /* the container's pages, offset >> 13 */
uint32_t process_test_store_size;      /* its bytes; 0: EXEC loads the program */
uint8_t process_test_calls;            /* FILE calls made, counted from 1      */
uint8_t process_test_ops[32];          /* the first calls' KFILE_OP_* values   */
uint8_t process_test_fail_at;          /* the call that fails; 0: none         */
int16_t process_test_fail_result;      /* what it returns                      */
uint8_t process_test_cwd_fail;         /* nonzero: the CWD slot is refused     */
uint8_t process_test_cwd_live;         /* one bit per pid holding a CWD slot   */
uint8_t process_test_bound;            /* objects open on the store            */
int16_t process_test_exec_result;      /* the last process_prepare() result    */
static uint32_t process_test_pos;
uint8_t vfs_workspace[VFS_WORKSPACE_SIZE];

/* The channel-call tables (kernel/ipc/ipc_call.asm in the kernel): no
 * endpoint row and no live channel. */
struct ipc_ep_row ipc_ep[IPC_EP_ROWS];
struct ipc_chan_row ipc_chan[IPC_CH_ROWS];

void vfs_process_exit(uint8_t pid)
{
	process_test_cwd_live &= (uint8_t)~(uint8_t)(1u << pid);
}

/* Isolated process image links lifecycle and its manager without a driver
 * composition. The booted images exercise the actual remapping gates. */
uint8_t kos_system_scopes_active(void)
{
	return 0u;
}

struct kos_view *kos_system_views(void)
{
	return (struct kos_view *)0;
}

int kos_xmem_system_invoke(struct kos_xmem_system_request *request)
{
	if (request->op != KOS_XMEM_MANAGER_PROCESS_RELEASE &&
	    request->op != KOS_XMEM_MANAGER_SEGMENT_ALLOC &&
	    request->op != KOS_XMEM_MANAGER_CODE_VIEW &&
	    request->op != KOS_XMEM_MANAGER_HANDLER_CLOSE) {
		return -KOS_EINVAL;
	}
	return kos_xmem_system_manage(request);
}

int kos_vfs_invoke(uint8_t selector, uint16_t argument)
{
	if (selector == KOS_VFS_POLICY_PROCESS_EXIT) {
		vfs_process_exit((uint8_t)argument);
		return 0;
	}
	return -KOS_EINVAL;
}

int kos_service_invoke(uint8_t selector, uint16_t argument)
{
	(void)argument;
	return selector == KOS_SERVICE_RT_RELEASE_PROCESS ? 0 : -KOS_EINVAL;
}

/* The EXE container loader's VFS and store calls (kernel/process/exec.c):
 * the image loads its one program with process_prepare_program, so the
 * container path finds no file unless a test filled the store. */
uint8_t kos_user_copy_staging[KOS_SYSCALL_STAGE_SIZE];

int vfs_ns_open(const char *norm, uint16_t flags, struct vfs_open *out)
{
	(void)norm;
	(void)flags;
	if (process_test_store_size == 0u) {
		return -KOS_ENOENT;
	}
	++process_test_bound;
	out->endpoint = 1u; /* a filesystem endpoint, not ROMFS */
	out->object = 1u;
	out->type = KOS_TYPE_FILE;
	out->kind = 0u;
	process_test_pos = 0u;
	return 0;
}

void vfs_object_release(uint8_t endpoint, uint8_t object)
{
	(void)endpoint;
	(void)object;
	if (process_test_bound != 0u) {
		--process_test_bound;
	}
}

/* Count the request and apply the injected failure; nonzero: return it. */
static int16_t process_test_request(uint8_t op, int16_t *result)
{
	if (process_test_calls < sizeof(process_test_ops)) {
		process_test_ops[process_test_calls] = op;
	}
	if (++process_test_calls == process_test_fail_at) {
		*result = process_test_fail_result;
		return 1;
	}
	return 0;
}

/* KFILE_OP_META (a struct kfs_stat into the buffer) and _SEEK (a five-byte
 * IN buffer: whence, then the offset).  Other requests: EINVAL. */
int16_t kos_ipc_call(uint8_t endpoint, struct kos_ipc_msg *msg)
{
	int16_t result;

	(void)endpoint;
	if (msg->op != KFILE_OP_META && msg->op != KFILE_OP_SEEK) {
		return -KOS_EINVAL;
	}
	if (process_test_request(msg->op, &result) != 0) {
		return result;
	}
	if (msg->op == KFILE_OP_META) {
		struct kfs_stat *st = (struct kfs_stat *)msg->buffer;

		st->type = KFS_TYPE_FILE;
		st->attributes = 0u;
		st->reserved = 0u;
		st->size = process_test_store_size;
		st->ctime = KFS_TIME_UNKNOWN;
		st->mtime = KFS_TIME_UNKNOWN;
		return 0;
	}
	{
		const uint8_t *request = (const uint8_t *)msg->buffer;

		process_test_pos = (uint32_t)request[1] | ((uint32_t)request[2] << 8) |
				   ((uint32_t)request[3] << 16) | ((uint32_t)request[4] << 24);
	}
	return 0;
}

/* KFILE_OP_READ: up to the slot image's length at the position, straight
 * into the pages it names. */
int16_t kos_ipc_call_pages(uint8_t endpoint, struct kos_ipc_msg *msg)
{
	const struct ipc_slot_image *image = (const struct ipc_slot_image *)msg->buffer;
	uint8_t map[KOS_DAT_ENTRIES];
	uint8_t slot = (uint8_t)(image->addr >> 13);
	uint16_t length = image->length;
	uint32_t left;
	int16_t result;

	(void)endpoint;
	if (process_test_request(msg->op, &result) != 0) {
		return result;
	}
	if (msg->op != KFILE_OP_READ) {
		return -KOS_EINVAL;
	}
	left = (process_test_pos < process_test_store_size)
		? process_test_store_size - process_test_pos : 0u;
	if (length > left) {
		length = (uint16_t)left;
	}
	map[slot] = image->page0;
	if (slot + 1u < KOS_DAT_ENTRIES) {
		map[slot + 1u] = image->page1;
	}
	if (length != 0u) {
		kos_pages_copy(&process_test_store_pages[(uint8_t)(process_test_pos >> 13)],
			       (uint16_t)process_test_pos & 0x1FFFu, map, image->addr,
			       length);
	}
	process_test_pos += length;
	return (int16_t)length;
}

/* The CODE-pair writer process_exec uses; this image does not run it. */
void kos_map_code(uint16_t pages)
{
	(void)pages;
}

int vfs_process_start(uint8_t pid, uint8_t parent_pid, uint8_t *std,
		      const char *origin)
{
	(void)parent_pid;
	(void)origin;
	if (process_test_cwd_fail != 0u) {
		return -KOS_ENOSPC;
	}
	process_test_cwd_live |= (uint8_t)(1u << pid);
	std[0] = 0u;
	std[1] = 0u;
	return 0;
}

void kos_rt_release_process(uint8_t pid)
{
	(void)pid;
}

uint8_t ipc_endpoint_flags(uint8_t number)
{
	(void)number;
	return 0u;
}

static uint16_t read_le16(uint16_t addr)
{
	const uint8_t *p = (const uint8_t *)addr;

	return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

/* SYS_EXEC: kernel/syscall.c's preflight (depth, frame, tail), then the
 * page loader and the launch. */
static void process_test_exec(uint16_t block)
{
	struct process_child child;
	uint8_t pid = process_current_pid();
	uint16_t args;
	uint16_t args_length;
	int result;

	if (!kos_syscall_block_ok(block, 8)) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	if (pid >= PROCESS_TABLE_SIZE ||
	    process_active_count() >= KOS_EXEC_MAX_DEPTH ||
	    kos_process_continuation_size() >
		    KOS_EXEC_FRAME_SAVE - KOS_EXEC_FRAME_SLACK) {
		kos_syscall_error(KOS_EBUSY);
		return;
	}
	args = read_le16((uint16_t)(block + 4u));
	args_length = read_le16((uint16_t)(block + 6u));
	if (args_length > KOS_STARTUP_TAIL_MAX ||
	    (args_length != 0u &&
	     !kos_syscall_buffer_ok(args, args_length))) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	if (process_test_store_size != 0u) {
		result = process_prepare("x", pid, args, args_length, &child, 0);
		process_test_exec_result = (int16_t)result;
	} else {
		result = process_prepare_program(&process_test_program, pid, args,
						 args_length, &child);
	}
	if (result != 0) {
		kos_syscall_error((uint8_t)(uint16_t)(0u - (uint16_t)result));
		return;
	}
	process_launch(&child);
	kos_syscall_success(process_last_status);
}

void kernel_syscall_dispatch(void)
{
	uint16_t block = kos_syscall_args;

	kos_syscall_error(KOS_ENOSYS);
	if (kos_syscall_number == KOS_SYSCALL_EXIT) {
		if (!kos_syscall_block_ok(block, 2)) {
			process_exit(KOS_EFAULT);
		}
		process_exit(read_le16(block));
	}
	if (kos_syscall_number == KOS_SYSCALL_EXEC) {
		process_test_exec(block);
		return;
	}
	if (kos_syscall_number == KOS_SYSCALL_EVENT_RETURN) {
		kos_event_return();
		return;
	}
	if ((kos_syscall_number >= KOS_SYSCALL_XMEM_ALLOC &&
	     kos_syscall_number <= KOS_SYSCALL_SEG_INFO) ||
	    kos_syscall_number == KOS_SYSCALL_VIEW_PREPARE ||
	    kos_syscall_number == KOS_SYSCALL_VIEW_RELEASE) {
		kos_xmem_dispatch(kos_syscall_number, block);
	}
}

/* The kernel launcher (depth 0): the page allocator from the build's
 * nucleus list, then the program at depth 1. */
void process_test_main(void)
{
	struct process_child child;
	int result;

	kos_pages_init(process_test_nucleus);
	result = process_prepare_program(&process_test_program,
					 PROCESS_KERNEL_PARENT, 0u, 0u, &child);
	if (result != 0) {
		process_test_launcher_error = (uint8_t)(uint16_t)(0u -
							     (uint16_t)result);
		return;
	}
	process_launch(&child);
	process_test_launcher_status = process_last_status;
}
