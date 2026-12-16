/* Diagnostic and RT policy execute in one prepared CODE window. */
#include "kernel/syscall/service.h"
#include "kernel/syscall/diag.h"
#include "kernel/event/event.h"
#include "kernel/ipc/ipc_private.h"
#include "kernel/memory/pages.h"
#include "kos/syscall.h"
#include "kernel/syscall/rt.h"
#include "kernel/syscall/xmem.h"
#include "kos/errno.h"
#include "kos/rt.h"


/**
 * Replace the serialized outer descriptor set. The validation/capture path
 * exits service CODE before the fixed caller publishes its frame or invokes
 * an endpoint. A returning copy may read the fixed descriptor and gate map.
 */
static int capture_ipc(const struct ipc_capture_request *request)
{
	uint8_t latch;
	struct ipc_desc *desc = &ipc_descs[0];

	ipc_desc_live = 0u;
	if (request->length == 0u || request->length > KOS_IPC_DESC_MAX ||
	    request->addr < KOS_USER_BUFFER_BASE || request->dir > 1u ||
	    (uint32_t)request->addr + request->length > 0x10000u) {
		return -KOS_EINVAL;
	}
	latch = ipc_gate_context();
	desc->dir = request->dir;
	desc->depth = ipc_call_depth;
	desc->latch = latch;
	desc->addr = request->addr;
	desc->length = request->length;
	desc->map = latch != 0u ? kos_caller_map() : (const uint8_t *)0;
	ipc_desc_live = 1u;
	return 0;
}

/** Execute the selected diagnostic or RT operation with service CODE mapped. */
int kos_service_dispatch(uint8_t number, uint16_t block)
{
	if (number == KOS_SERVICE_IPC_CAPTURE) {
		return capture_ipc((const struct ipc_capture_request *)block);
	}
	switch (number) {
	case KOS_SYSCALL_PERSONALITY:
		kos_personality_enter(block);
		break;
	case KOS_SYSCALL_NOTIFY:
		kos_event_notify(block);
		break;
	case KOS_SYSCALL_DIAG_MEM_READ:
		kos_diag_mem_read(block);
		break;
	case KOS_SYSCALL_DIAG_MEM_WRITE:
		kos_diag_mem_write(block);
		break;
	case KOS_SYSCALL_DIAG_IO_IN:
		kos_diag_io_in(block);
		break;
	case KOS_SYSCALL_DIAG_IO_OUT:
		kos_diag_io_out(block);
		break;
	case KOS_SYSCALL_DIAG_SYSTEM_INFO:
		kos_diag_system_info(block);
		break;
	case KOS_SYSCALL_RT_REGISTER:
		kos_rt_register(block);
		break;
	case KOS_SYSCALL_RT_RELEASE:
		kos_rt_release();
		break;
	case KOS_SYSCALL_RT_INFO:
		kos_rt_info(block);
		break;
	case KOS_SERVICE_RT_BOOT:
		kos_rt_boot();
		break;
	case KOS_SERVICE_RT_RELEASE_PROCESS:
		kos_rt_release_process((uint8_t)block);
		break;
	default:
		kos_syscall_error(KOS_ENOSYS);
		break;
	}
	return 0;
}
