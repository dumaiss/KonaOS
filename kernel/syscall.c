/*
 * KonaOS syscall dispatcher.
 *
 * The assembly gate converts the public register ABI to private C state.
 * Argument blocks occupy 0100h-1FFFh in the caller's page zero, mapped at
 * system entry 0. Buffers occupy 0100h-DFFFh and resolve through the caller
 * page list, including zones; DAT copy windows transfer their bytes.
 * GETINFO keeps the caller's page-0 identity in its page0 field.
 * Failure returns A = KOS_E*, carry set and HL = 0; success clears carry
 * and returns the primary result in HL. Reserved calls return ENOSYS.
 */

#include "kos/rt.h"
#include "memory.h"
#include "kernel/syscall/rt.h"
#include "kernel/syscall/service.h"
#include "kernel/memory/view.h"
#include "kernel.h"
#include "kos/syscall.h"
#include "kos/ipc.h"
#include "kos/seg.h"
#include "process.h"
#include "kos/protocol.h"
#include "ioc_protocol.h"

#include "kernel/event/event.h"
#include "kernel/ipc/ipc.h"
#include "kernel/memory/pages.h"
#include "kernel/vfs/vfs.h"
#include "kernel/vfs/nucleus_policy.h"

#include "kernel/irq/irq_private.h"

#include "syscall/diag.h"
#include "syscall/object.h"
#include "syscall/xmem.h"

/**
 * Assembly gate-owned request number, read by serialized fixed dispatcher.
 * Child syscalls may overwrite it across synchronous parent suspension;
 * parent continuation must not rely on its old value.
 */
uint8_t kos_syscall_number;
/**
 * Assembly gate-owned raw caller page-zero argument address. Each body
 * validates full size before dereference; no ownership of user storage
 * transfers.
 */
uint16_t kos_syscall_args;
/**
 * Serialized result errno byte, published by C helpers and consumed by
 * assembly return; meaningful as error only when result_c is set.
 */
uint8_t kos_syscall_result_a;
/**
 * Serialized carry marker: zero for success, one for error. This memory byte
 * is not the CPU carry flag until gate return.
 */
uint8_t kos_syscall_result_c;
/**
 * Serialized primary result word; error helper clears it. Common gate
 * installs it after restoring caller mapping/register context.
 */
uint16_t kos_syscall_result_hl;

/**
 * Shared 64-byte nucleus-owned staging for serialized syscall copy helpers.
 * Consumers bound chunks, supply validated caller ranges and do not retain
 * bytes across calls. Storage survives caller mapping changes; no
 * reentrant/IRQ use.
 */
uint8_t kos_user_copy_staging[KOS_SYSCALL_STAGE_SIZE];

/**
 * Copy length bytes from validated caller-map user_src into shared staging,
 * returning zero. Caller enforces length <= KOS_SYSCALL_STAGE_SIZE and user
 * range; neither is checked here. Nonreentrant copy windows/staging, no IRQ
 * use; mapping identity includes open zones.
 */
uint8_t kos_syscall_copy_from_caller(uint16_t user_src, uint16_t length)
{
	kos_pages_copy(kos_caller_map(), user_src, (const uint8_t *)0,
		       (uint16_t)kos_user_copy_staging, length);
	return 0u;
}

/**
 * Copy length staging bytes to validated caller-map user_dst, returning zero.
 * Caller bounds length by KOS_SYSCALL_STAGE_SIZE and validates range. Staging
 * must already be filled; shared copy windows forbid reentry/IRQ use.
 */
uint8_t kos_syscall_copy_to_caller(uint16_t user_dst, uint16_t length)
{
	kos_pages_copy((const uint8_t *)0, (uint16_t)kos_user_copy_staging,
		       kos_caller_map(), user_dst, length);
	return 0u;
}

/**
 * Decode two readable borrowed bytes little-endian; no range check, alignment
 * requirement, ownership transfer or state change.
 */
static uint16_t read_le16(const uint8_t *p)
{
	return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

/**
 * Publish HL result, A=0 and carry-clear marker in shared gate result state.
 * Caller owns serialized syscall dispatch; actual CPU registers/flags are
 * installed by assembly return.
 */
void kos_syscall_success(uint16_t result)
{
	kos_syscall_result_hl = result;
	kos_syscall_result_a = 0;
	kos_syscall_result_c = 0;
}

/**
 * Publish HL=0, A=err and carry-set marker in shared gate state. err is a
 * positive KOS_E* supplied by caller; no validation or immediate CPU flag
 * change.
 */
void kos_syscall_error(uint8_t err)
{
	kos_syscall_result_hl = 0;
	kos_syscall_result_a = err;
	kos_syscall_result_c = 1;
}

/**
 * Return whether addr starts in 0100h..1FFFh and len fits before 2000h
 * without wrap. Zero len still requires an in-window address. This checks
 * arithmetic only; syscall gate supplies caller page zero at system entry 0.
 */
uint8_t kos_syscall_block_ok(uint16_t addr, uint16_t len)
{
	if (addr < KOS_SYSCALL_WINDOW_BASE ||
	    addr >= KOS_SYSCALL_WINDOW_END) {
		return 0;
	}
	return len <= (uint16_t)(KOS_SYSCALL_WINDOW_END - addr);
}

/* Local result/window aliases preserve the shared diag.h helper contract. */
#define syscall_success	kos_syscall_success
#define syscall_error	kos_syscall_error
#define block_ok	kos_syscall_block_ok

/**
 * Return whether addr starts in 0100h..DFFFh and len fits below E000h without
 * wrap. Zero length still needs valid start; no memory access or page
 * ownership check.
 */
uint8_t kos_syscall_buffer_ok(uint16_t addr, uint16_t len)
{
	if (addr < KOS_USER_BUFFER_BASE || addr >= KOS_USER_BUFFER_END) {
		return 0;
	}
	return len <= (uint16_t)(KOS_USER_BUFFER_END - addr);
}


/**
 * Decode two-byte exit status from valid caller block and terminate via
 * process_exit. Invalid block terminates with KOS_EFAULT rather than
 * returning an error. Both paths abandon caller stack and never return.
 */
static void syscall_exit(uint16_t block)
{
	uint16_t status;

	/*
	 * SYS_EXIT does not return.  A malformed block cannot be reported,
	 * so it is defined to exit with KOS_EFAULT.
	 */
	if (!block_ok(block, 2)) {
		process_exit(KOS_EFAULT);
	}
	status = read_le16((const uint8_t *)block);
	process_exit(status);
}

/**
 * Validate six-byte argument window and current pid, then write size, ABI,
 * pid, page-zero identity and flags directly into caller page zero. Return
 * size or EINVAL; no allocation or mapping transition.
 */
static void syscall_getinfo(uint16_t block)
{
	uint8_t pid;
	uint8_t *record;

	if (!block_ok(block, KOS_GETINFO_SIZE)) {
		syscall_error(KOS_EINVAL);
		return;
	}
	pid = process_current_pid();
	if (pid >= PROCESS_TABLE_SIZE) {
		syscall_error(KOS_EINVAL);
		return;
	}
	record = (uint8_t *)block;
	record[0] = (uint8_t)KOS_GETINFO_SIZE;
	record[1] = (uint8_t)KOS_GETINFO_ABI;
	record[2] = pid;
	/*: the process's page-0 page (process.h). */
	record[3] = process_table[pid].page0;
	{
		uint16_t flags = process_table[pid].flags;

		record[4] = (uint8_t)(flags & 0xFFu);
		record[5] = (uint8_t)(flags >> 8);
	}
	syscall_success(KOS_GETINFO_SIZE);
}

/**
 * Look up /ioc and send IOC_CMD_RESET by nucleus peer call. A missing
 * publication or an endpoint the call admission refuses as absent returns
 * ENODEV; every other returning call yields EIO regardless of its status. Successful hardware reset cannot return. This routine does
 * not locally DI, stop CTC channels or jump to ROM; those effects belong to
 * controller reset.
 */
static void syscall_reboot(void)
{
	/*
	 * The board reboots through the IOC (architecture 2.7.5): the
	 * IOC driver sends RESET, the controller holds the Z80 in reset,
	 * stops the RT clock and releases it into the pass-mode ROM view
	 * (the reset also stops the CTC through the backplane).  The call
	 * returns only when no reset came: a build without the IOC driver
	 * (KOS_ENODEV) or a controller that did not take the command
	 * (KOS_EIO).
	 */
	struct kos_ipc_msg msg;
	int publication = kos_vfs_invoke(KOS_VFS_POLICY_ENDPOINT, (uint16_t)"/ioc");
	uint8_t ioc = publication > 0 ? (uint8_t)publication : 0u;

	if (ioc == 0u) {
		syscall_error(KOS_ENODEV);
		return;
	}
	/* KIOC_OP_COMMAND register form: DE = the command, no buffer. */
	msg.op = KIOC_OP_COMMAND;
	msg.object = 0u;
	msg.de = IOC_CMD_RESET;
	msg.hl = 0u;
	msg.buffer = 0u;
	msg.word = 0u;
	if (kos_ipc_call(ioc, &msg) == -KOS_ENODEV) {
		syscall_error(KOS_ENODEV);
		return;
	}
	syscall_error(KOS_EIO);
}

/**
 * Prepare one child for a validated caller block. VFS owns the normalized
 * path and workspace for the duration of the restoring policy call.
 * The temporary request ends with this frame, before parent suspension.
 *
 * Implementation walkthrough:
 * 1. Validate the optional tail before the loader can acquire pages.
 * 2. Stage extent coordinates only for EXEC_EXTENT, then return VFS status. Only the prepared
 *    child description survives this call.
 */
static int syscall_exec_prepare(uint16_t block, uint8_t pid,
				struct process_child *child)
{
	struct kos_vfs_prepare_request request;
	uint16_t args = read_le16((const uint8_t *)(block + 4));
	uint16_t args_length = read_le16((const uint8_t *)(block + 6));

	/* Phase 1: Validate the optional tail. A zero length ignores its pointer. */
	if (args_length > KOS_STARTUP_TAIL_MAX ||
	    (args_length != 0 && !kos_syscall_buffer_ok(args, args_length))) {
		return -KOS_EINVAL;
	}
	if (kos_system_scopes_active() != 0u) {
		return -KOS_EBUSY;
	}
	/* Phase 2: VFS binds and loads the file with its prepared CODE visible.
	 * Provider IPC and the restoring VFS gate preserve the caller context.
	 */
	request.child = child;
	request.path = (const char *)read_le16((const uint8_t *)block);
	request.path_length = read_le16((const uint8_t *)(block + 2));
	request.parent = pid;
	request.args = args;
	request.args_length = args_length;
	request.bounded = kos_syscall_number == KOS_SYSCALL_EXEC_EXTENT;
	if (request.bounded) {
		const struct kos_exec_extent_args *extent = (const struct kos_exec_extent_args *)block;

		request.extent.base = extent->base;
		request.extent.length = extent->length;
	}
	return kos_vfs_invoke(KOS_VFS_POLICY_PREPARE_USER, (uint16_t)&request);
}

/**
 * Preflight caller block, VFS readiness, depth and continuation size. Translate
 * preparation refusals to the public errors and publish child status after
 * resuming the parent.
 *
 * Implementation walkthrough:
 * 1. Check the selected block size, then phase, depth and continuation before allocation.
 * 2. Prepare through a temporary frame and report any refusal.
 * 3. Launch after loader and VFS lifetimes end, then publish the child's
 *    status when its exit resumes this frame.
 */
static void syscall_exec(uint16_t block)
{
	struct process_child child;
	uint8_t pid = process_current_pid();
	int result;

	/* Phase 1: Preflight without acquiring a child slot or pages. */
	if (!block_ok(block, kos_syscall_number == KOS_SYSCALL_EXEC_EXTENT
		      ? sizeof(struct kos_exec_extent_args) : sizeof(struct kos_exec_args))) {
		syscall_error(KOS_EINVAL);
		return;
	}
	if (pid >= PROCESS_TABLE_SIZE || kos_vfs_invoke(KOS_VFS_POLICY_PHASE, 0u) != VFS_PHASE_READY) {
		syscall_error(KOS_EBUSY);
		return;
	}
	/*
	 * Depth and frame-size refusals allocate nothing.  The preflight
	 * measures this handler's frame; the copy the launch gate takes is
	 * deeper by KOS_EXEC_FRAME_SLACK at most (see process.h).
	 */
	if (process_active_count() >= KOS_EXEC_MAX_DEPTH) {
		syscall_error(KOS_EBUSY);
		return;
	}
	if (kos_process_continuation_size() >
	    KOS_EXEC_FRAME_SAVE - KOS_EXEC_FRAME_SLACK) {
		syscall_error(KOS_EBUSY);
		return;
	}
	/* Phase 2: Prepare and report any refusal after the helper returns. */
	result = syscall_exec_prepare(block, pid, &child);
	if (result != 0) {
		/*
		 * Malformed containers (EXE_EXEC_ERR_* <= -0x20) are EINVAL
		 * - except two codes: a container that is well formed but
		 * needs more than the machine has (no free memory for a
		 * segment, no free slot) is KOS_ENOSPC, and one built for
		 * another CPU board is KOS_EBOARD, as abi/kos/syscall.h
		 * documents for SYS_EXEC.  Every other code is a
		 * -KOS_E* passed through.
		 */
		syscall_error(result == EXE_EXEC_ERR_NOSPACE
				      ? KOS_ENOSPC
				      : (result == EXE_EXEC_ERR_BOARD
						 ? KOS_EBOARD
						 : (result <= -0x20
							    ? KOS_EINVAL
							    : (uint8_t)(uint16_t)(0u -
								(uint16_t)result))));
		return;
	}
	/* Phase 3: Suspend with the preparation frame gone. */
	process_launch(&child);
	syscall_success(process_last_status);
}

/**
 * Forward a captured XMEM selector and its caller page-zero block through
 * the native manager. The syscall result remains owned by the selected
 * public body, except when admission fails before a body can execute.
 */
static void syscall_xmem(uint8_t number, uint16_t block)
{
	struct kos_xmem_system_request request;
	int result;

	request.op = KOS_XMEM_MANAGER_DISPATCH;
	request.view = number;
	request.offset = block;
	result = kos_xmem_system_invoke(&request);
	if (result != 0) {
		syscall_error((uint8_t)-result);
	}
}

/**
 * Serialized fixed-core dispatcher for gate-owned request/result globals.
 * Publish ENOSYS before family routing. The manager balances its admitted
 * CODE and DATA scopes before returning. Other returning bodies publish
 * results; valid exit, event return and personality can abandon this call.
 * SP and interrupt restoration belong to the assembly crossing.
 *
 * Implementation walkthrough:
 * 1. Install default refusal before any family or individual dispatch.
 * 2. Route the object family and invoke the admitted XMEM manager.
 * 3. Dispatch remaining bodies, including the nonreturning transitions.
 */
void kernel_syscall_dispatch(void)
{
	uint8_t selector = kos_syscall_number;

	/* Phase 1: The default for an unassigned selector is ENOSYS. */
	syscall_error(KOS_ENOSYS);
	if (selector > KOS_SYSCALL_VIEW_RELEASE) {
		return;
	}

	/*
	 * Object and namespace family (06h, 08h-0Bh, 13h, 15h): bind, unbind,
	 * enumeration, directories, path operations and executable origin.
	 * 07h is unassigned (ENOSYS).
	 */
	/* Phase 2: Route the object family and admit the XMEM manager.
	 */
	if ((selector >= KOS_SYSCALL_BIND &&
	     selector <= KOS_SYSCALL_GETCWD &&
	     selector != KOS_SYSCALL_BIND + 1u) ||
	    selector == KOS_SYSCALL_NS_OP || selector == KOS_SYSCALL_EXEC_ORIGIN) {
		int result = kos_vfs_invoke(selector, kos_syscall_args);

		if (result < 0) {
			syscall_error((uint8_t)-result);
		} else if (selector == KOS_SYSCALL_EXEC_ORIGIN) {
			syscall_success((uint16_t)result);
		}
		return;
	}

	/*
	 * Extended-memory family: alloc, free, read, write, info,
	 * publication and segment info (20h-26h). 27h is unassigned.
	 */
	if (selector >= KOS_SYSCALL_XMEM_ALLOC &&
	    selector <= KOS_SYSCALL_SEG_INFO) {
		syscall_xmem(selector, kos_syscall_args);
		return;
	}
	/* The view calls (2Eh-2Fh) are the family's too on. */
	if (selector == KOS_SYSCALL_VIEW_PREPARE ||
	    selector == KOS_SYSCALL_VIEW_RELEASE) {
		syscall_xmem(selector, kos_syscall_args);
		return;
	}

	/* Phase 3: Dispatch remaining individual bodies; successful nonreturning
	 * transitions abandon this frame.
	 */
	switch (selector) {
	case KOS_SYSCALL_EXIT:
		syscall_exit(kos_syscall_args);
		break;
	case KOS_SYSCALL_GETINFO:
		syscall_getinfo(kos_syscall_args);
		break;
	case KOS_SYSCALL_EXEC:
	case KOS_SYSCALL_EXEC_EXTENT:
		syscall_exec(kos_syscall_args);
		break;
	case KOS_SYSCALL_REBOOT:
		syscall_reboot();
		break;
	case KOS_SYSCALL_EVENT_RETURN:
		kos_event_return();
		break;
	case KOS_SYSCALL_PERSONALITY:
	case KOS_SYSCALL_NOTIFY:
	case KOS_SYSCALL_DIAG_MEM_READ:
	case KOS_SYSCALL_DIAG_MEM_WRITE:
	case KOS_SYSCALL_DIAG_IO_IN:
	case KOS_SYSCALL_DIAG_IO_OUT:
	case KOS_SYSCALL_DIAG_SYSTEM_INFO:
	case KOS_SYSCALL_RT_REGISTER:
	case KOS_SYSCALL_RT_RELEASE:
	case KOS_SYSCALL_RT_INFO: {
		int result = kos_service_invoke(selector, kos_syscall_args);

		if (result != 0) {
			syscall_error((uint8_t)-result);
		}
		break;
	}
	default:
		break;
	}
}
