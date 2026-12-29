/* Movable event subscription policy. The shared event table stays common. */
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
#include "kernel/memory/view.h"

#include "mod.h"
#include "platform.h"
/**
 * Convert a negative subsystem status to the positive syscall errno byte.
 * Callers supply a negative result; this helper neither releases resources nor
 * normalizes a positive status.
 */
static void event_fail(int result)
{
	kos_syscall_error((uint8_t)(uint16_t)(0u - (uint16_t)result));
}

/**
 * Send KOS_OP_SUBSCRIBE to the channel's endpoint by peer call: C = object,
 * DE = sub (0 requests unsubscribe). Return the endpoint's status, or ENODEV
 * when the endpoint has no channel-call row; callers decide whether to
 * ignore failure.
 */
static int event_subscribe(uint8_t endpoint, uint8_t object, uint8_t sub)
{
	struct kos_ipc_msg msg;

	msg.op = KOS_OP_SUBSCRIBE;
	msg.object = object;
	msg.de = sub;
	msg.hl = 0u;
	msg.buffer = 0u;
	msg.word = 0u;
	return kos_ipc_call(endpoint, &msg);
}

/**
 * Implement SYS_NOTIFY on a caller-supplied page-zero argument address. See event.h
 * for errors and lifetime. Implementation walkthrough: validate the block and
 * the channel row (the call's three compares), locate the existing pair, handle unsubscribe or validate a
 * subscriber, reserve a free row under IRQ lock, call the driver, then publish
 * handler/trampoline. Reservation failure changes no row; driver refusal frees
 * only the new row owner. Unsubscribe ignores driver status after local
 * removal; handler replacement does not reissue SUBSCRIBE.
 */
void kos_event_notify(uint16_t block)
{
	struct kos_notify_args *args = (struct kos_notify_args *)block;
	struct kos_event_row *row = (struct kos_event_row *)0;
	const struct ipc_chan_row *channel;
	uint8_t endpoint;
	uint8_t object;
	uint8_t pid = process_current_pid();
	uint8_t sub = 0u;
	uint8_t i;
	int result;

	/* Phase 1: validate caller block and the caller's live channel row. */
	if (!kos_syscall_block_ok(block, (uint16_t)sizeof(*args)) ||
	    pid >= PROCESS_TABLE_SIZE || args->reserved != 0u ||
	    (args->handle & IPC_CH_ROW_MASK) >= IPC_CH_ROWS) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	channel = &IPC_CHANNELS(pid)[args->handle & IPC_CH_ROW_MASK];
	if (channel->tag != args->handle || channel->owner != pid) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	endpoint = (uint8_t)(channel->endpoint & IPC_CH_ENDPOINT_MASK);
	object = channel->object;
	/* Phase 2: locate existing pair before deciding removal/replacement/allocation. */
	for (i = 0u; i < KOS_EVENT_MAX; ++i) {
		if (kos_event_table[i].owner == KOS_EVENT_OWNER(pid) &&
		    kos_event_table[i].handle == args->handle) {
			row = &kos_event_table[i];
			sub = (uint8_t)(i + 1u);
			break;
		}
	}
	/* Phase 3 removal: invalidate local row under IRQ lock; ignore driver status. */
	if (args->handler == 0u) {
		uint8_t token = irq_arch_lock();

		if (row == (struct kos_event_row *)0) {
			irq_arch_unlock(token);
			kos_syscall_error(KOS_ENOENT);
			return;
		}
		row->owner = 0u;
		row->pending = 0u;
		row->missed = 0u;
		PROCESS(pid).bindings_used &= ~(1u << i);
		irq_arch_unlock(token);
		(void)event_subscribe(endpoint, object, 0u);
		kos_syscall_success(0u);
		return;
	}
	/* Phase 3 subscription: the endpoint, its capability and both code
	 * addresses before reservation. */
	if (ipc_ep[endpoint].code3 == 0u) {
		kos_syscall_error(KOS_ENODEV); /* no channel-call row */
		return;
	}
	if ((ipc_endpoint_flags(endpoint) & MOD_EP_EVENTS) == 0u) {
		kos_syscall_error(KOS_ENOTSUP);
		return;
	}
	/* The handler and the trampoline are application code in the owner's
	 * own image: the window's lower bound up to common memory. */
	if (args->handler < KOS_SYSCALL_WINDOW_BASE ||
	    args->handler >= KOS_COMMON_BASE ||
	    args->trampoline < KOS_SYSCALL_WINDOW_BASE ||
	    args->trampoline >= KOS_COMMON_BASE) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	/* Phase 4: reserve free slot under lock, then call driver; refusal frees owner only. */
	if (row == (struct kos_event_row *)0) {

		uint8_t token = irq_arch_lock();

		for (i = 0u; i < KOS_EVENT_MAX; ++i) {
			if (kos_event_table[i].owner == 0u) {
				row = &kos_event_table[i];
				sub = (uint8_t)(i + 1u);
				break;
			}
		}
		if (row == (struct kos_event_row *)0) {
			irq_arch_unlock(token);
			kos_syscall_error(KOS_ENOSPC);
			return;
		}
		row->owner = KOS_EVENT_OWNER(pid);
		row->handle = args->handle;
		row->pending = 0u;
		row->missed = 0u;
		irq_arch_unlock(token);
		result = event_subscribe(endpoint, object, sub);
		if (result != 0) {
			token = irq_arch_lock();
			row->owner = 0u;
			irq_arch_unlock(token);
			event_fail(result < 0 ? result : -KOS_EBUSY);
			return;
		}
	}
	/* Phase 5: publish delivery code after driver acceptance; replacement skips IPC. */
	EVENT_BINDING(pid, i).handler = args->handler;
	EVENT_BINDING(pid, i).trampoline = args->trampoline;
	EVENT_BINDING(pid, i).bank = process_current_page0();
	EVENT_BINDING(pid, i).sub = sub;
	PROCESS(pid).bindings_used |= 1u << i;
	kos_syscall_success(0u);
}
