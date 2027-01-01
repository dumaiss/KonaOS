/* KonaOS kernel-private device-event interface (kernel/event).
 *
 * A device event is a signal a resident driver raises for an application
 * that subscribed to it: the driver keeps owning its interrupt and calls
 * event_post(), and the nucleus delivers the event to the subscriber - once
 * the subscriber is the process running again - by building a 22-byte frame
 * on the program's own stack and returning to the libkos trampoline.  The
 * rules are architecture 4.5/4.10; the frame layout, the pick/enter/unwind
 * primitives and every cell they read live in kernel/event/event_common.asm
 * (common memory: the delivery runs under the application's own latch).
 *
 * This header owns the table shape the assembly and the C halves share, the
 * fixed post path, service syscall bodies and fixed teardown bodies.  The
 * table is 4 subscriptions, one per (process, handle) pair, plus one
 * current handler frame.
 *
 * Ledger (docs/memory.md): the table and the delivery state are permanent
 * common memory, reachable while an interrupt selects the handler's
 * checked CODE and DATA entries.
 */

#ifndef KONAOS_KERNEL_EVENT_EVENT_H
#define KONAOS_KERNEL_EVENT_EVENT_H

#include "kos/types.h"

/* Subscriptions: one row per (process, handle).  A second NOTIFY on a
 * handle the process already subscribed to replaces the handler. */
#define KOS_EVENT_MAX 4u

/* Row stride in bytes; the assembly walks the table with this stride and
 * reads the offsets below.  tests/test_events.py pins the two against each
 * other. */
#define KOS_EVENT_ROW_SIZE 6u
#define KOS_EVENT_OWNER(pid) ((uint8_t)((pid) + 1u))
#define KOS_EVENT_OFF_OWNER 0u
#define KOS_EVENT_OFF_HANDLE 1u
#define KOS_EVENT_OFF_PENDING 2u
#define KOS_EVENT_OFF_MISSED 4u

/** IRQ-visible mailbox. Zero owner is vacant, counters saturate.
 * The same index locates the owner's binding in its DATA5 record. */
struct kos_event_row {
	uint8_t owner, handle;
	uint16_t pending, missed;
};
struct kos_event_binding {
	uint16_t trampoline, handler;
	uint8_t bank, sub;
};
#define EVENT_BINDING(pid, i) (((struct kos_event_binding *)PROCESS(pid).bindings)[i])
extern uint8_t kos_event_owner;

/**
 * Common subscription pool, lifetime of the kernel. Init clears it before
 * drivers post; notify/teardown own row binding and serialized ISR posts own
 * counters. Assembly delivery sees it in either DAT context.
 */
extern struct kos_event_row kos_event_table[KOS_EVENT_MAX];
/** The active owner's four bytes move together at a context switch. */
extern uint8_t kos_event_in_handler, kos_event_frame_context;
extern uint16_t kos_event_frame;
/**
 * Common single-transition pointer selected by pick; zero means no deliverable
 * row. Valid only under the masked exit/EVENT_RETURN sequence until enter
 * consumes it; not the subscription record type.
 */
extern uint16_t kos_event_row;
/**
 * Common single-transition mapping value: 0 system, nonzero working page-zero
 * identity. Exit checks and EVENT_RETURN set it with IRQs masked before
 * pick/enter/unwind.
 */
extern uint8_t kos_event_context;
/**
 * Common advisory scan hint, set by posts and recomputed by pick. It may
 * remain set after unsubscribe or initialization; owner/pending checks
 * determine actual delivery.
 */
extern uint8_t kos_event_maybe;
/** Each live SDK sleeper publishes its encoded owner in the matching row
 * under DI. The posting IRQ never follows a displaced process pointer. */
extern volatile uint8_t kos_event_sleeping[KOS_EVENT_MAX], kos_event_wake;

/* --- common primitives (kernel/event/event_common.asm) ------------------- */

/**
 * Return the active slot plus one, or zero while detached. Gate and IRQ
 * callers use the same common byte. The in_irq argument is ignored and
 * the mapper is unchanged. The owner survives a provider's DATA5 loan.
 */
uint8_t kos_event_post_context(uint8_t in_irq);

/**
 * Assembly IRQ-exit helper: with IRQs masked, restored interrupted context and
 * saved register blocks still live, return if no application event is
 * deliverable, otherwise build a process-stack frame and enter the trampoline
 * through EI/RETI or EI/RET after acknowledgement. Assembly callers only.
 */
void kos_event_irq_exit(void);
/**
 * Assembly syscall-exit helper: requires restored caller mapping/SP, result
 * globals and ABI-preserved registers. Deliver only for an enabled caller
 * returning below common; otherwise return unchanged. Delivery embeds syscall
 * results and never returns to the gate.
 */
void kos_event_syscall_exit(void);

/**
 * Return kos_gate_saved_sp + 2, the frame above the trampoline RST return PC.
 * Requires an active EVENT_RETURN gate and readable common saved state; no
 * frame validation or ownership transfer.
 */
uint16_t kos_event_return_frame(void);

/**
 * With IRQs masked, scan the lowest pending row matching kos_event_context,
 * excluding active handlers; publish its address in kos_event_row and return
 * that address, or zero. Common state only; no DAT change. The hint is
 * advisory and is cleared/rebuilt during a full scan.
 */
uint16_t kos_event_pick(void);

/**
 * Consume the selected row and published per-owner frame with IRQs masked.
 * Mark handler active, save its mapping identity, restore working context,
 * switch to frame stack and drain pending/missed. Enter trampoline through
 * EI/RET with BC=handler, HL=count, DE=missed. No ordinary return.
 */
void kos_event_enter(void);

/**
 * Consume frame in HL (sdcccall(1)), restore kos_event_context before SP, then
 * alternate and primary registers and interrupted PC. Caller supplies a valid
 * 22-byte frame on mapped permanent stack pages and masks IRQs. Leaves via
 * EI/RET; does not preserve a disabled original IFF.
 */
void kos_event_unwind(uint16_t frame);

/* --- fixed-core body (kernel/event/event.c) ------------------------------ */

/**
 * Clear mailboxes, active owner, frame and scan hint before driver
 * initialization. Requires exclusive startup access in system context.
 * Does not allocate storage or enable interrupts.
 */
void kos_event_init(void);

/**
 * Post to sub in 1..KOS_EVENT_MAX; invalid/free rows are ignored. bank is the
 * encoded gate or running owner: match saturates pending and sets the
 * hint. An eligible SDK sleeper also earns pending and wake debt. Other
 * mismatches saturate missed. Fixed code/common state; no lock
 * internally, so caller serializes against teardown and other posts.
 */
void kos_event_post(uint16_t sub, uint8_t bank);

/* --- event service and fixed return bodies   --------------------- */

/**
 * SYS_NOTIFY: block is a checked page-zero kos_notify_args address for the
 * running process; handle is one of its live channels. Success returns
 * syscall result 0; invalid block/reserved/code range or a handle that is
 * not a live channel of the caller gives EINVAL, unsubscribe without a row
 * gives ENOENT, an endpoint without a channel-call row gives ENODEV, an
 * endpoint without events gives ENOTSUP,
 * full table gives ENOSPC. New driver negative status propagates; positive
 * refusal becomes EBUSY. New binding lives until handle/process teardown or
 * unsubscribe; handler/trampoline are borrowed process code below common.
 * Existing binding only replaces code pointers. Unsubscribe removes locally
 * and ignores driver refusal. Runs through the system-context syscall gate;
 * not reentrant.
 */
void kos_event_notify(uint16_t block);

/**
 * SYS_EVENT_RETURN: valid handler delivery closes handler-owned views, drains
 * another event or unwinds the saved frame with IRQs enabled. Invalid pid/flag
 * returns syscall EINVAL. Thus only the valid path never returns; requires the
 * trampoline-created frame and active gate.
 */
void kos_event_return(void);

/**
 * Remove rows matching pid/handle under saved-IFF IRQ lock and return how
 * many matched. No driver call: VFS sends the endpoint its unsubscribe and
 * KOS_OP_RELEASE. Caller owns serialized handle teardown; unrelated
 * rows/handler flag remain.
 */
uint8_t kos_event_handle_release(uint8_t pid, uint8_t handle);

/**
 * Remove all pid rows and clear its handler flag when pid is in range, under
 * saved-IFF IRQ lock. Caller separately releases process mappings/views; no
 * driver notification or validation error.
 */
void kos_event_process_exit(uint8_t pid);

#endif /* KONAOS_KERNEL_EVENT_EVENT_H */
