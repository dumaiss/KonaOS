/* Fixed event return and subscription lifetime state. */
#include "kos/errno.h"
#include "kos/ipc.h"
#include "kos/object.h"
#include "kos/protocol.h"
#include "kos/syscall.h"
#include "kos/types.h"

#include "process.h"

#include "kernel/event/event.h"
#include "kernel/ipc/ipc.h"
#include "kernel/irq/irq_private.h"
#include "kernel/syscall/diag.h"
#include "kernel/syscall/xmem.h"
#include "kernel/vfs/vfs.h"
#include "kernel/memory/view.h"

#include "mod.h"
#include "platform.h"

/**
 * Implementation walkthrough: validate that the running process owns an active
 * delivery, then mask IRQs
 * before closing handler views and reading delivery state. Reuse the
 * trampoline frame for another pending row or unwind to the interrupted PC.
 * Invalid state returns EINVAL; valid delivery leaves through common assembly
 * with interrupts enabled. No ordinary C return on the valid path.
 */
void kos_event_return(void)
{
	uint8_t pid = process_current_pid();
	uint16_t frame;
	uint8_t iff;
	uint8_t zone;
	uint8_t tops = 0u;
	struct kos_xmem_system_request request;

	/* Phase 1: reject invalid delivery before abandoning ordinary syscall return. */
	if (pid >= KOS_EVENT_IN_HANDLER_SIZE ||
	    kos_event_in_handler[pid] == 0u) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	/* Masked from here on: the syscall body runs with the caller's
	 * interrupt state, and every interrupt exit check rewrites
	 * kos_event_context, so an interrupt between loading the frame's latch
	 * and the unwind would hand the program the nucleus's mapping.  The
	 * enter and the unwind both leave with EI, so nothing restores this. */
	/* Phase 2: retain exclusion across handler-view cleanup and frame/latch recovery. */
	iff = irq_arch_lock();
	/* A live DATA stack or CODE activation is rooted in a nonzero zone top.
	 * Empty tops leave the interrupted home map and prepared descriptors
	 * intact. Owner changes already retargeted the current process pointers. */
	for (zone = 0u; zone < KOS_ZONES_MAX; ++zone) {
		tops |= kos_zone_state[pid].top[zone];
	}
	/* For any live top, settle handler-owned views under manager CODE before
	 * returning to the fixed event boundary. The scope gate applies to both
	 * paths, including handlers that never open a view. */
	request.op = KOS_XMEM_MANAGER_HANDLER_CLOSE;
	request.view = pid;
	if (kos_system_scopes_active() != 0u ||
	    (tops != 0u && kos_xmem_system_invoke(&request) != 0)) {
		irq_arch_unlock(iff);
		kos_syscall_error(KOS_EBUSY);
		return;
	}
	kos_event_in_handler[pid] = 0u;
	frame = kos_event_return_frame();
	kos_event_frame[pid] = frame;
	kos_event_context = kos_event_frame_context[pid];
	/* Phase 3: reuse frame for next delivery, otherwise restore interrupted execution. */
	while (kos_event_pick() != 0u) {
		kos_event_enter();
	}
	kos_event_unwind(frame);
}

/**
 * Under saved-IFF IRQ lock, invalidate matching (pid, handle) rows and clear
 * counters and code pointers; return how many rows matched. It leaves
 * bank/handle/reserved and the global hint untouched because owner=0 makes
 * them inert. VFS, not this body, tells the endpoint (unsubscribe).
 */
uint8_t kos_event_handle_release(uint8_t pid, uint8_t handle)
{
	uint8_t token = irq_arch_lock();
	uint8_t dropped = 0u;
	uint8_t i;

	for (i = 0u; i < KOS_EVENT_MAX; ++i) {
		if (kos_event_table[i].owner == pid &&
		    kos_event_table[i].handle == handle) {
			kos_event_table[i].owner = 0u;
			kos_event_table[i].pending = 0u;
			kos_event_table[i].missed = 0u;
			kos_event_table[i].handler = 0u;
			kos_event_table[i].trampoline = 0u;
			++dropped;
		}
	}
	irq_arch_unlock(token);
	return dropped;
}

/**
 * Invalidate all rows owned by pid under saved-IFF IRQ lock; clear its in-
 * handler flag when in range. Frame/latch slots and stale non-owner fields
 * remain inert. Caller performs process/view teardown separately; this does
 * not call the driver.
 */
void kos_event_process_exit(uint8_t pid)
{
	uint8_t token = irq_arch_lock();
	uint8_t i;

	for (i = 0u; i < KOS_EVENT_MAX; ++i) {
		if (kos_event_table[i].owner == pid) {
			kos_event_table[i].owner = 0u;
			kos_event_table[i].pending = 0u;
			kos_event_table[i].missed = 0u;
			kos_event_table[i].handler = 0u;
			kos_event_table[i].trampoline = 0u;
		}
	}
	if (pid < KOS_EVENT_IN_HANDLER_SIZE) {
		kos_event_in_handler[pid] = 0u;
	}
	irq_arch_unlock(token);
}
