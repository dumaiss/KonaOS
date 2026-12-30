/* Diagnostic and RT policy execute in one prepared CODE window. */
#include "kernel/syscall/service.h"
#include "kernel/syscall/diag.h"
#include "kernel/event/event.h"
#include "kernel/memory/pages.h"
#include "kos/syscall.h"
#include "kernel/syscall/rt.h"
#include "kernel/syscall/setting.h"
#include "kernel/syscall/xmem.h"
#include "kos/errno.h"
#include "kos/rt.h"
#include "kos/setting.h"


/** Execute the selected diagnostic or RT operation with service CODE mapped. */
int kos_service_dispatch(uint8_t number, uint16_t block)
{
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
	case KOS_SYSCALL_SETTING:
		return kos_setting(block);
	case KOS_SERVICE_ROOT_SHELL:
		return kos_setting_root_shell();
	case KOS_SERVICE_RT_BOOT:
		kos_rt_boot();
		break;
	case KOS_SYSCALL_EXEC_ORIGIN:
	case KOS_SERVICE_ORIGIN_SET:
	case KOS_SERVICE_PUBLISH:
	case KOS_SERVICE_FINISH:
	case KOS_SERVICE_CHOOSE:
	case KOS_SERVICE_INPUT:
	case KOS_SYSCALL_WAIT:
		return kos_process_service(number, block);
	case KOS_SERVICE_RT_RELEASE_PROCESS:
		kos_rt_release_process((uint8_t)block);
		return kos_process_service(number, block);
	default:
		kos_syscall_error(KOS_ENOSYS);
		break;
	}
	return 0;
}
