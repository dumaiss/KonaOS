/* Process policy runs in the serialized services pair. DATA5 is its
 * record aperture. No provider is called with a borrowed DATA6 pointer. */
#include "kernel/syscall/service.h"
#include "kernel/syscall/diag.h"
#include "kernel/memory/pages.h"
#include "kernel/vfs/vfs.h"
#include "kernel/ipc/ipc.h"
#include "kernel/event/event.h"
#include "kos/syscall.h"
#include "kos/errno.h"
#include "kos/protocol.h"
#include "hardware.h"
#include "kernel/irq/irq_private.h"
#include "process.h"

#define NONE PROCESS_NO_PROCESS
#define VISIT 253u
#define BOOT 254u
#define CURRENT PROCESS(process_running_pid)
#define INPUT 4u
#define PARKED_INPUT 5u
#define QUEUE_COUNT 6u
#define READY 0u
#define PARKED 2u
struct queue { uint8_t head, tail; };
static struct queue queues[QUEUE_COUNT];
static uint8_t turns, exclusive, live;
/* The root has ended while others live. They have until leave_at to save,
 * then all are ended as KILL does it. No program starts meanwhile. */
#define LEAVE_TICKS 781u /* 5 s */
enum { STAYING, SAVING, ENDING };
static uint8_t leaving;
static uint16_t leave_at;
/* Latched reasons and the selection of a sleeping WAIT_MASK, by slot.
 * INPUT is a level and never latched. Publication clears both. Global
 * only for the map. */
uint8_t ev_pending[PROCESS_TABLE_SIZE], ev_wait_mask[PROCESS_TABLE_SIZE];
/* Valid while the stored selection has TIMEOUT: a process_clock value on
 * the active list, the ticks still to wait on the parked one. */
uint16_t ev_deadline[PROCESS_TABLE_SIZE];
static char spelling[KOS_PATH_MAX];
extern uint8_t kos_gate_saved_iff;

/** Append a detached record. No other outstanding queue owns its links. */
static void append(uint8_t q, uint8_t pid)
{
	struct queue *list = &queues[q];
	struct process *p = &PROCESS(pid);
	p->next = NONE;
	p->prev = list->tail;
	if (list->tail == NONE) list->head = pid;
	else PROCESS(list->tail).next = pid;
	list->tail = pid;
}

/** Unlink an exact member, including removal from the middle on notification. */
static void unlink(uint8_t q, uint8_t pid)
{
	struct queue *list = &queues[q];
	struct process *p = &PROCESS(pid);
	if (p->next == NONE) list->tail = p->prev;
	else PROCESS(p->next).prev = p->prev;
	if (p->prev == NONE) list->head = p->next;
	else PROCESS(p->prev).next = p->next;
}

/** Membership of the active exclusive chain is independent of parentage. */
static uint8_t eligible(struct process *p)
{
	return exclusive == NONE || (p->leader == exclusive &&
		p->leader_gen == PROCESS(exclusive).generation);
}

/** Mark runnable. A wake never changes the consumed quantum. */
static void ready(uint8_t pid)
{
	struct process *p = &PROCESS(pid);
	p->state = PROCESS_READY;
	if (eligible(p)) {
		append(READY + p->level, pid);
		process_peers = 1u;
	} else append(PARKED + p->level, pid);
}

/** Consume the selected reasons together. Later ones wait for the next call. */
static uint8_t take(uint8_t pid, uint8_t mask, uint8_t input)
{
	uint8_t bits = ev_pending[pid] & mask;
	ev_pending[pid] ^= bits;
	return bits | (input & mask);
}

/** Ticks left until a process_clock value, zero once it has passed. */
static uint16_t until(uint16_t when)
{
	uint16_t left = when - process_clock;
	return left > KOS_TICKS_MAX ? 0 : left;
}

/** Ticks left of an active limit. */
static uint16_t remaining(uint8_t pid)
{
	return until(ev_deadline[pid]);
}

/** Complete a sleeping WAIT_MASK in its saved HL before it becomes ready.
 * A limit that passed at the same time is reported with the other reasons. */
static void complete(uint8_t pid, uint8_t input)
{
	struct process *p = &PROCESS(pid);
	if (p->wait != KOS_WAIT_MASK) return;
	if ((ev_wait_mask[pid] & KOS_EV_TIMEOUT) && eligible(p) && !remaining(pid))
		input |= KOS_EV_TIMEOUT;
	p->regs[12] = take(pid, ev_wait_mask[pid], input);
	p->regs[13] = 0;
	ev_wait_mask[pid] = 0;
}

/** Waits that a device callback can end. Masked waits latch other reasons
 * and carry no epoch, so a callback could be lost before arming. */
static uint8_t credited(struct process *p)
{
	return p->bindings_used && p->wait >= KOS_WAIT_KEYS && p->wait != KOS_WAIT_MASK;
}

/** Match a live standard or explicit input tag before sleeping. A sleeping
 * process cannot close or lend its channel. No pointer crosses suspension. */
static uint8_t input_route(uint8_t tag)
{
	struct ipc_chan_row *row;
	uint8_t ep;
	if (!tag || (tag & IPC_CH_ROW_MASK) >= IPC_CH_ROWS) return INPUT_RETRY;
	row = &IPC_CHANNELS(process_running_pid)[tag & IPC_CH_ROW_MASK];
	ep = row->endpoint & IPC_CH_ENDPOINT_MASK;
	if (row->owner != process_running_pid || row->tag != tag || ep >= IPC_EP_META_ROWS)
		return INPUT_RETRY;
	if (ipc_ep_meta[ep].class == KOS_CLASS_HID) return INPUT_HID;
	if (ipc_ep_meta[ep].class == KOS_CLASS_SERIAL) return INPUT_SERIAL;
	return INPUT_RETRY;
}

/** Older callers have only a keyboard tag in WAIT. Take the sole
 * live ordinary mouse channel if none was selected explicitly. */
static int pointer_claim(void)
{
	uint8_t i, tag = 0, endpoint = 0;
	if (input_mouse_owner)
		return input_mouse_owner == process_running_pid + 1u ? 0 : -KOS_EBUSY;
	for (i = 0; i < IPC_CH_ROWS; ++i) {
		struct ipc_chan_row *row = &IPC_CHANNELS(process_running_pid)[i];
		if (row->owner != process_running_pid || row->object ||
		    row->endpoint >= IPC_EP_META_ROWS ||
		    ipc_ep_meta[row->endpoint].class != KOS_CLASS_MOUSE) continue;
		if (tag) return -KOS_EINVAL;
		tag = row->tag;
		endpoint = row->endpoint;
	}
	if (!tag) return -KOS_EINVAL;
	return input_claim(tag, endpoint);
}

/** Inspect only matching subscriptions. Under DI publish the owner for
 * eligible SDK waits or revoke it before any detach or retirement. */
static uint8_t subscriptions(uint8_t pid, uint8_t enable)
{
	uint8_t i, pending = 0, owner = KOS_EVENT_OWNER(pid);
	for (i = 0; i < KOS_EVENT_MAX; ++i) {
		struct kos_event_row *row = &kos_event_table[i];
		if (row->owner != owner) continue;
		kos_event_sleeping[i] = enable ? owner : 0;
		if (row->pending) pending = 1;
	}
	return pending;
}

/** Reduce available causes to those that satisfy one route. */
static uint8_t input_source(uint8_t route, uint8_t available, uint8_t hints)
{
	uint8_t source = route & available;
	if (source & INPUT_MOUSE) return INPUT_MOUSE;
	if ((route & INPUT_CONSOLE) && !source) {
		if (!(hints & INPUT_OWNER)) source = available & INPUT_HID;
		if (!source) source = available & INPUT_SERIAL;
	}
	return source;
}

/** Rebase the eligible FIFO under DI. One readiness sample admits its
 * oldest matching waiter per source. Independent retries and subscribed
 * posts are tested even behind an unrelated head. A long kernel visit
 * saturates the age. Every remaining deadline stays within 64 ticks. */
static void input_tick(uint8_t hints)
{
	uint8_t pid, next, routes = 0, limit = 255, elapsed = process_age;
	/* Phase 1. Only sampled causes may claim a route. The two keyboard
	 * aliases share a short retry if either reader encounters a fault. */
	uint8_t available = hints & INPUT_READY;
	process_age = kos_event_wake = 0;
	for (pid = queues[INPUT].head; pid != NONE; pid = next) {
		struct process *p = &PROCESS(pid);
		uint8_t retry = (uint8_t)p->retry;
		uint8_t route = p->target, source = input_source(route, available, hints);
		uint8_t timed = p->wait == KOS_WAIT_MASK && (ev_wait_mask[pid] & KOS_EV_TIMEOUT);
		uint16_t left = timed ? remaining(pid) : 0;
		next = p->next;
		/* Phase 2. Retire eligibility before publishing a runnable owner.
		 * Pending posts survive parking. Mere misses never satisfy WAIT. */
		uint8_t input = source || (route && retry <= elapsed &&
		    (!(route & INPUT_MOUSE) || input_legacy || input_delay ||
		     input_visited || (hints & INPUT_SHORT)));
		if (input || (timed && !left) || (credited(p) && subscriptions(pid, 1))) {
			available &= ~source;
			if (p->bindings_used) subscriptions(pid, 0);
			unlink(INPUT, pid);
			complete(pid, input);
			ready(pid);
			continue;
		}
		/* A limit has no route. It keeps the tick checked and may need
		 * several visits, since the age holds at most 255 ticks. */
		if (timed) {
			if (left < limit) limit = left;
			routes |= INPUT_RETRY;
		}
		if (route) {
			/* An empty, healthy POINTER expiry needs only the existing
			 * mask reconciliation. Leave this subscription published
			 * until the detached service rechecks causes and posts. */
			if (retry <= elapsed) {
				input_work = 2;
				retry = 64u;
			} else retry -= elapsed;
			if ((route & INPUT_MOUSE) && input_legacy && retry > input_legacy)
				retry = input_legacy;
			if (retry > 16u && (route & (INPUT_HID | INPUT_CONSOLE | INPUT_MOUSE))) {
				if (hints & INPUT_SHORT) retry = 16u;
				else routes |= INPUT_LONG;
			}
			p->retry = retry;
			if (retry < limit) limit = retry;
			routes |= route;
		}
	}
	/* Phase 3. Publish the earliest retry, independent of FIFO order. */
	/* A failed visit leaves one repair obligation in this same
	 * epoch, even with no clients. The visit's own ticks already
	 * count against ordinary waiters, not against a fresh retry. */
	if (input_visited) {
		input_delay = input_visited == 2 ? 16u : 0u;
		if (input_delay) input_work = 0;
	} else if (input_delay) {
		if (input_delay <= elapsed) {
			input_delay = 0;
			input_work = 2;
		} else input_delay -= elapsed;
	}
	if (input_delay) {
		if (input_delay < limit) limit = input_delay;
		routes |= INPUT_RETRY;
	}
	/* The end of the saving time needs the tick, even if every program
	 * sleeps or a single one is busy. */
	if (leaving == SAVING) {
		uint16_t left = until(leave_at);
		if (left < limit) limit = left;
		routes |= INPUT_RETRY;
	}
	/* A due repair can precede turn expiry. Keep CTC2 checking for
	 * selection even if there is no other waiting or ready process. */
	if (input_work) routes |= INPUT_RETRY;
	process_input = routes;
	process_limit = limit;
}

/** Transfer the two links before clearing the source. Keep byte stores
 * explicit so the target compiler retains the source address throughout. */
static void transfer(struct queue *to, struct queue *from)
{
	to->head = from->head;
	to->tail = from->tail;
	from->head = NONE;
	from->tail = NONE;
}

/** Move the two whole runnable lists on entry or exit from an exclusive
 * chain. The destination is empty. Waiting records retain their wait kind. */
static void move_queues(uint8_t dst, uint8_t src)
{
	uint8_t i, token = irq_arch_lock();
	if (input_mouse_tag) {
		input_mouse_parked = src == READY;
		input_work = 2;
	}
	/* Freeze active deadlines before parking. Revoke only the rows of
	 * those owners and retain their already-earned pending counts. */
	/* Physical repair survives either transfer, independent of owner. */
	if (process_input) input_tick(0);
	if (src == READY) {
		for (i = queues[INPUT].head; i != NONE; i = PROCESS(i).next) {
			if (PROCESS(i).bindings_used) subscriptions(i, 0);
			/* Time stands still for a parked limit too. */
			ev_deadline[i] -= process_clock;
		}
	}
	for (i = 0; i < 2u; ++i)
		transfer(&queues[dst+i], &queues[src+i]);
	/* Only admitted input owners may cost a probe. A notification
	 * detaches an unrelated sleeper directly from its parked list. */
	i = src == READY ? INPUT : PARKED_INPUT;
	transfer(&queues[i ^ 1u], &queues[i]);
	process_input = process_age = 0;
	if (input_delay || (src == PARKED && queues[INPUT].head != NONE)) {
		uint8_t routes = 0;
		for (i = queues[INPUT].head; i != NONE; i = PROCESS(i).next)
{
			routes |= PROCESS(i).target;
			if (src == PARKED) ev_deadline[i] += process_clock;
		}
		input_tick(routes ? input_sample(routes) : 0);
	}
	irq_arch_unlock(token);
}

/** Start a fresh session or publish a fully prepared direct child.
 * Validate exclusivity before touching queues. Record parent incarnation,
 * first-entry operands and desired service level. Publish eligibility last. */
static int publish(const struct process_child *child)
{
	uint8_t pid = child->pid, i;
	struct process *p = &PROCESS(pid);
	uint8_t flags = process_start_flags;
	/* Phase 1: new boot starts only after the last survivor retires. */
	if (process_running_pid == NONE) {
		for (i = 0; i < QUEUE_COUNT; ++i) queues[i].head = queues[i].tail = NONE;
		exclusive = NONE;
		live = turns = 0;
		leaving = STAYING;
	} else {
		if (leaving) return -KOS_EBUSY;
		if ((flags & KOS_START_EXCLUSIVE) && exclusive != NONE) return -KOS_EBUSY;
		p->parent_gen = CURRENT.generation;
		p->level = CURRENT.level;
	}
	/* Phase 2: the fresh stack receives trap and entry only at dispatch. */
	if (flags & 3u) p->level = (flags & 3u) - 1u;
	p->sp = child->stack_top;
	p->status = child->entry;
	p->kind = RESUME_FIRST;
	ev_pending[pid] = ev_wait_mask[pid] = 0;
	++live;
	/* Phase 3: entering the domain forces the parent off CPU at gate exit.
	 * Its ordinary children stay detached until a blocking child wait. */
	if (exclusive != NONE) p->state = PROCESS_HELD;
	else {
		if (flags & KOS_START_EXCLUSIVE) {
			move_queues(PARKED, READY);
			exclusive = p->leader = pid;
			p->leader_gen = p->generation;
			process_forced = 1;
		}
		ready(pid);
	}
	return 0;
}

/** End the sleep of a detached waiter. CHILD and SIGNAL own no links. */
static void wake(uint8_t pid)
{
	struct process *p = &PROCESS(pid);
	if (p->wait != KOS_WAIT_CHILD && p->wait != KOS_WAIT_SIGNAL) {
		uint8_t token = irq_arch_lock();
		if (p->bindings_used) subscriptions(pid, 0);
		unlink(eligible(p) ? INPUT : PARKED_INPUT, pid);
		if (process_input) input_tick(0);
		irq_arch_unlock(token);
	}
	ready(pid);
}

/** Wake a signal or input waiter. Only a real notification changes sequence. */
static void signal_process(uint8_t pid)
{
	struct process *p = &PROCESS(pid);
	++p->sequence;
	if (p->state == PROCESS_WAITING && p->wait != KOS_WAIT_CHILD &&
	    p->wait != KOS_WAIT_EVENTS && p->wait != KOS_WAIT_MASK) wake(pid);
}

/** Latch reasons. Only a matching WAIT_MASK ends its sleep. */
static void post(uint8_t pid, uint8_t bits)
{
	struct process *p = &PROCESS(pid);
	ev_pending[pid] |= bits;
	if (p->state == PROCESS_WAITING && p->wait == KOS_WAIT_MASK &&
	    (ev_wait_mask[pid] & bits)) {
		complete(pid, 0);
		wake(pid);
	}
}

/** Test for the same process or a living descendant. A retired parent has
 * already orphaned its children, so every followed link is current. */
static uint8_t below(uint8_t pid, uint8_t top)
{
	while (pid != top) {
		struct process *p = &PROCESS(pid);
		uint8_t parent = p->parent;
		if (parent >= PROCESS_TABLE_SIZE ||
		    PROCESS(parent).generation != p->parent_gen) return 0;
		pid = parent;
	}
	return 1;
}

/**
 * Mark a process and its living descendants, or with NONE every process.
 * Each one retires itself through the return trap at its next turn, see
 * choose(). Nothing is released here. The caller may be a member.
 */
static void mark(uint8_t top)
{
	uint8_t i;
	for (i = 0; i < PROCESS_TABLE_SIZE; ++i) {
		struct process *p = &PROCESS(i);
		if (p->state == PROCESS_FREE || p->state == PROCESS_DONE ||
		    p->state == PROCESS_HELD || (top != NONE && !below(i, top))) continue;
		p->flags |= PROCESS_FLAG_KILLED;
		if (p->state == PROCESS_WAITING) wake(i);
	}
	/* A running member must not return to its program. */
	if (process_running_pid != NONE && (CURRENT.flags & PROCESS_FLAG_KILLED))
		process_forced = 1;
}

/**
 * The leader of the active exclusive chain must outlive its blocked
 * descendants, so refuse a request that touches the chain. The root and a
 * never-admitted process are refused also. A held descendant is discarded
 * by its parent's exit.
 */
static int kill_family(uint8_t top)
{
	struct process *p = &PROCESS(top);
	if (p->state == PROCESS_HELD) return -KOS_EHELD;
	if (p->flags & PROCESS_FLAG_KERNEL_PARENT) return -KOS_ENOTSUP;
	if (exclusive != NONE && (eligible(p) || below(exclusive, top))) return -KOS_EBUSY;
	mark(top);
	return 0;
}

/**
 * Patch a suspended WAIT before making the owner eligible. Its saved AF
 * may straddle two pages. Stage the actual mapping and both bytes outside
 * DATA5/6 before the restoring copy. Carry and A are the only defined AF
 * outputs. The armed WAIT saved zero HL for the error path.
 */
static void wait_load_error(struct process *owner)
{
	uint8_t map[8], i;
	uint8_t af[2];
	for (i = 0; i != 8; ++i) map[i] = owner->actual[i];
	af[0] = 1;
	af[1] = KOS_ELOAD;
	owner->regs[12] = owner->regs[13] = 0;
	kos_driver_copy(0, (uint16_t)af, map, owner->sp, 2);
}

/** Retire a detached process after its resources are gone. Remove each
 * never-admitted child through normal rollback outside the service mapping.
 * Orphan running children, reclaim abandoned statuses, and deliver one
 * exact result to a sleeping parent or leave a collectable completion. */
static int finish(uint8_t pid)
{
	struct process *p = &PROCESS(pid);
	uint8_t i, parent = p->parent;
	/* Phase 1: only a live direct child can name this incarnation. */
	for (i = 0; i < PROCESS_TABLE_SIZE; ++i) {
		struct process *c = &PROCESS(i);
		if (c->state == PROCESS_FREE || c->parent != pid ||
		    c->parent_gen != p->generation) continue;
		c->parent = NONE;
		if (c->state == PROCESS_HELD) { --live; return i; }
		if (c->state == PROCESS_DONE) process_recycle(i);
	}
	/* Phase 2: no admitted descendant can outlive a blocked leader. */
	if (exclusive == pid) {
		exclusive = NONE;
		move_queues(READY, PARKED);
	}
	--live;
	if (p->flags & PROCESS_FLAG_KERNEL_PARENT) {
		process_last_status = p->status;
		process_last_load_failed = p->load_failed;
		/* The next root starts after the last program has ended. No
		 * exclusive chain is active: a root blocks while it runs. */
		if (live) {
			uint8_t token = irq_arch_lock();
			leaving = SAVING;
			leave_at = process_clock + LEAVE_TICKS;
			if (!process_input) process_age = 0;
			input_tick(0);
			irq_arch_unlock(token);
		}
	}
	/* Phase 3: caller saves precede any child execution. Patch the saved
	 * result before callback delivery or direct restoration. */
	if (parent < PROCESS_TABLE_SIZE && PROCESS(parent).generation != p->parent_gen)
		parent = NONE;
	/* Every process learns of every end, and a parent of both reasons at
	 * once. This serialized visit completes before anyone can test the
	 * identity. */
	for (i = 0; i < PROCESS_TABLE_SIZE; ++i) {
		uint8_t bits = i == parent ? KOS_EV_DEATH | KOS_EV_CHILD : KOS_EV_DEATH;
		ev_pending[i] |= bits;
		if (ev_wait_mask[i] & bits) post(i, bits);
	}
	if (parent != NONE) {
		struct process *owner = &PROCESS(parent);
		signal_process(parent);
		if (owner->state == PROCESS_WAITING && owner->wait == KOS_WAIT_CHILD &&
		    owner->target == pid && owner->target_gen == p->generation) {
			if (p->load_failed) wait_load_error(owner);
			else {
				owner->regs[12] = (uint8_t)p->status;
				owner->regs[13] = (uint8_t)(p->status >> 8);
			}
			ready(parent);
		} else {
			p->state = PROCESS_DONE;
			return NONE;
		}
	}
	process_recycle(pid);
	return NONE;
}

/** Signals and callback delivery advance independently. KEYS and
 * POINTER observe both sources. The older notification operations retain their sequence. */
static uint32_t wait_epoch(struct process *p, uint8_t op)
{
	if (op == KOS_WAIT_EVENTS || op == KOS_WAIT_WATCH_EVENTS)
		return p->deliveries;
	if (op == KOS_WAIT_KEYS || op == KOS_WAIT_POINTER || op == KOS_WAIT_WATCH_KEYS)
		return p->deliveries + p->sequence;
	return p->sequence;
}

/**
 * Check a WAIT_MASK request, then return its ready reasons or zero to sleep.
 *
 * Implementation walkthrough:
 * 1. Refuse undefined fields before any claim or consumption.
 * 2. Resolve the input route as KEYS or POINTER do and sample it once.
 * 3. A poll also reports INPUT if the route cannot be judged without a read.
 *    An armed wait gets that case from its recovery deadline instead.
 */
static int mask_request(const struct kos_wait_mask_args *a)
{
	struct process *p = &CURRENT;
	uint8_t mask = a->mask, input = 0, tag = a->input;
	/* Phase 1. TIMEOUT is implied by a limit and never selected. */
	if (!kos_syscall_block_ok((uint16_t)a, sizeof(*a)) || a->reserved ||
	    (mask & KOS_EV_TIMEOUT) || (a->flags & ~KOS_WAIT_WITH_POINTER) ||
	    (!(mask & KOS_EV_INPUT) && (a->flags || tag)) ||
	    (!mask && a->ticks == KOS_FOREVER) ||
	    (a->ticks > KOS_TICKS_MAX && a->ticks != KOS_FOREVER)) return -KOS_EINVAL;
	p->target = 0;
	/* Phase 2. The same admission rules as the token waits. */
	if (mask & KOS_EV_INPUT) {
		uint8_t route, hints, token;
		if (!kos_gate_saved_iff || kos_event_in_handler) return -KOS_EBUSY;
		route = input_route(tag ? tag : p->standard[1]);
		if (tag && route != INPUT_HID) return -KOS_EINVAL;
		if (!tag && route == INPUT_HID) route = INPUT_CONSOLE;
		if (a->flags) {
			int rc = pointer_claim();
			if (rc < 0) return rc;
			if (route == INPUT_RETRY) route = 0;
			route |= INPUT_MOUSE;
		}
		p->target = route;
		token = irq_arch_lock();
		hints = input_sample(route);
		irq_arch_unlock(token);
		/* Phase 3. */
		if (input_source(route, hints & INPUT_READY, hints) ||
		    (a->ticks == KOS_POLL && (route == INPUT_RETRY || (hints & INPUT_SHORT) ||
		     ((route & INPUT_MOUSE) && (input_legacy || input_work || input_delay)))))
			input = KOS_EV_INPUT;
	}
	return take(process_running_pid, mask, input);
}

/** Validate the operation before publishing a wait or consuming a child.
 * WATCH writes the epoch before returning through possible delivery. */
static int wait_request(uint16_t block)
{
	struct kos_wait_args *a = (struct kos_wait_args *)block;
	struct process *p = &CURRENT, *c;
	uint8_t op, pid;
	uint16_t result = 0;
	if (!kos_syscall_block_ok(block, sizeof(*a))) return -KOS_EINVAL;
	op = a->operation;
	pid = a->id.slot;
	/* Phase 1: notification predicate and explicit yield. */
	if (op == KOS_WAIT_OBSERVE || op == KOS_WAIT_WATCH_KEYS ||
	    op == KOS_WAIT_WATCH_EVENTS) {
		a->id.slot = process_running_pid;
		a->id.generation = wait_epoch(p, op);
	} else if (op == KOS_WAIT_YIELD) {
		process_forced = process_peers;
	} else if (op == KOS_WAIT_SELF) {
		a->id.slot = process_running_pid;
		a->id.generation = p->generation;
	} else if (op == KOS_WAIT_MASK) {
		const struct kos_wait_mask_args *m = (const struct kos_wait_mask_args *)block;
		int rc = mask_request(m);
		if (rc < 0) return rc;
		if (!rc && m->ticks) {
			pid = m->mask;
			if (m->ticks != KOS_FOREVER) {
				pid |= KOS_EV_TIMEOUT;
				ev_deadline[process_running_pid] = process_clock + m->ticks;
			}
			ev_wait_mask[process_running_pid] = pid;
			goto arm;
		}
		result = rc;
	} else if (op == KOS_WAIT_SIGNAL || op == KOS_WAIT_INPUT ||
	           (op >= KOS_WAIT_KEYS && op <= KOS_WAIT_EVENTS)) {
		if (op >= KOS_WAIT_KEYS && (!kos_gate_saved_iff || kos_event_in_handler))
			return -KOS_EBUSY;
		if (op == KOS_WAIT_EVENTS && !p->bindings_used) return -KOS_ENOENT;
		if (a->id.generation == wait_epoch(p, op)) {
			if (op == KOS_WAIT_EVENTS) p->target = 0;
			else if (op != KOS_WAIT_SIGNAL) {
				if (op == KOS_WAIT_INPUT) pid = 0;
				p->target = input_route(pid ? pid : p->standard[1]);
				if (pid && p->target != INPUT_HID) return -KOS_EINVAL;
				if (!pid && p->target == INPUT_HID) p->target = INPUT_CONSOLE;
				if (op == KOS_WAIT_POINTER) {
					int rc = pointer_claim();
					if (rc < 0) return rc;
					if (p->target == INPUT_RETRY) p->target = 0;
					p->target |= INPUT_MOUSE;
				}
			}
			goto arm;
		}
	} else {
		/* Phase 2: validate full identity and parent before consuming. */
		if ((op > KOS_WAIT_POLL && op != KOS_WAIT_NOTIFY && op != KOS_WAIT_KILL &&
		     op != KOS_WAIT_NOTIFY_MASK && op != KOS_WAIT_ALIVE) ||
		    pid >= PROCESS_TABLE_SIZE) return -KOS_EINVAL;
		c = &PROCESS(pid);
		if (op == KOS_WAIT_ALIVE) {
			/* Loading and held programs have not ended. */
			result = c->state && c->state != PROCESS_PREPARED &&
				c->state != PROCESS_DONE && c->generation == a->id.generation;
			kos_syscall_success(result);
			return 0;
		}
		if (!c->state || c->state == PROCESS_PREPARED ||
		    c->generation != a->id.generation) return -KOS_ESTALE;
		if (op == KOS_WAIT_NOTIFY) {
			if (c->state == PROCESS_DONE) return -KOS_ESTALE;
			signal_process(pid);
		} else if (op == KOS_WAIT_NOTIFY_MASK) {
			uint8_t bits;
			if (!kos_syscall_block_ok(block, sizeof(struct kos_notify_mask_args)))
				return -KOS_EINVAL;
			bits = ((const struct kos_notify_mask_args *)block)->bits;
			if (!bits || (bits & ~KOS_EV_USER)) return -KOS_EINVAL;
			if (c->state == PROCESS_DONE) return -KOS_ESTALE;
			post(pid, bits);
		} else if (op == KOS_WAIT_KILL) {
			int rc;
			if (c->state == PROCESS_DONE) return -KOS_ESTALE;
			rc = kill_family(pid);
			if (rc < 0) return rc;
		} else {
			if (c->parent != process_running_pid ||
			    c->parent_gen != p->generation) return -KOS_EINVAL;
			if (c->state == PROCESS_DONE) {
				if (c->load_failed) {
					process_recycle(pid);
					return -KOS_ELOAD;
				}
				result = c->status;
				process_recycle(pid);
			} else {
				if (op == KOS_WAIT_POLL)
					return c->state == PROCESS_HELD ? -KOS_EHELD : -KOS_EAGAIN;
				if (c->state == PROCESS_HELD) {
					c->leader = exclusive;
					c->leader_gen = PROCESS(exclusive).generation;
					ready(pid);
				}
				p->target = pid;
				p->target_gen = c->generation;
				goto arm;
			}
		}
	}
	kos_syscall_success(result);
	return 0;
arm:
	/* Phase 3: complete the return before surrendering the CPU. */
	p->wait = op;
	p->state = PROCESS_WAITING;
	process_forced = 1;
	kos_syscall_success(0);
	return 0;
}

/** Complete a new wait under DI after detaching the register image.
 * Check a post from inside the gate before publishing device ownership.
 * Then append once, recording an independent deadline in the FIFO epoch.
 * A final level check covers arrivals on either side of arming. */
static void detach_wait(uint8_t pid)
{
	struct process *p = &PROCESS(pid);
	uint8_t hint, retry, timed;
	/* Phase 1. The original INPUT and SIGNAL rules include enabled
	 * pending events at detach, with no off-CPU subscription credit.
	 * A masked wait leaves such an event for its next return. */
	if (p->wait != KOS_WAIT_MASK && p->kind == RESUME_IRQ && !p->event[0] && kos_event_maybe &&
	    subscriptions(pid, 0)) {
		ready(pid);
		return;
	}
	if (p->wait == KOS_WAIT_SIGNAL) return;
	if (credited(p)) subscriptions(pid, 1);
	append(INPUT, pid);
	timed = p->wait == KOS_WAIT_MASK && (ev_wait_mask[pid] & KOS_EV_TIMEOUT);
	if (!p->target && !timed) return;
	/* Phase 2. An existing epoch is below the first deadline after the
	 * safe-boundary probe. The first owner starts a new epoch. */
	if (!process_input) {
		process_age = 0;
		process_limit = 255;
	}
	if (timed) {
		/* An age beyond the byte only brings the first check forward. */
		uint16_t left = remaining(pid) + process_age;
		process_input |= INPUT_RETRY;
		if (left < process_limit) process_limit = left;
		if (!p->target) return;
	}
	process_input |= p->target;
	hint = input_sample(process_input);
	if ((p->target & INPUT_MOUSE) && input_legacy) retry = input_legacy;
	else if (p->target == INPUT_RETRY) retry = 16u;
	else if (p->target == INPUT_SERIAL) retry = 64u;
	else if (hint & INPUT_SHORT) retry = 16u;
	else {
		retry = 64u;
		process_input |= INPUT_LONG;
	}
	/* Age is below the first deadline. At most 63 + 64 fits in a byte. */
	retry += process_age;
	p->retry = retry;
	if (retry < process_limit) process_limit = retry;
	/* Phase 3. No IRQ, provider or competing reader can interleave. */
	if ((hint & INPUT_READY) || ((hint & INPUT_SHORT) && (process_input & INPUT_LONG)))
		input_tick(hint);
}

/** Charge every selected turn, even after an early yield. With two busy
 * levels the cycle is interactive, interactive, background. Empty levels
 * donate their turns. Return NONE for idle or BOOT after a drained session. */
static int choose(void)
{
	uint8_t q, pid;
	struct process *next;
	if (process_running_pid != NONE) {
		struct process *p = &CURRENT;
		if (p->state == PROCESS_RUNNING) ready(process_running_pid);
		else if (p->state == PROCESS_WAITING && p->wait != KOS_WAIT_CHILD)
			detach_wait(process_running_pid);
	}
	/* A valid sentinel can only be returned after the caller's
	 * pending posts and sleep eligibility have been published. */
	if (input_work && !input_visited) return VISIT;
	input_visited = 0;
	q = turns == 2u;
	if (queues[q].head == NONE) q ^= 1u;
	pid = queues[q].head;
	if (pid == NONE) return live ? NONE : BOOT;
	if (++turns == 3u) turns = 0u;
	unlink(q, pid);
	next = &PROCESS(pid);
	next->state = PROCESS_RUNNING;
	if (next->flags & PROCESS_FLAG_KILLED) {
		/* A first launch without an entry reaches the return trap on the
		 * empty permanent stack. An active-handler mark admits no further callback, and
		 * a tick in common code cannot switch before the trap masks it. */
		next->kind = RESUME_FIRST;
		next->sp = next->load_stack;
		next->status = 0;
		next->event[0] = 1;
	}
	process_peers = queues[0].head != NONE || queues[1].head != NONE;
	return pid;
}

/** Copy a bounded origin into services staging before any driver copy
 * displaces DATA6. Reject both endpoint pages before writing user bytes. */
static int origin_query(uint16_t block)
{
	const struct kos_exec_origin_args *args = (const struct kos_exec_origin_args *)block;
	const uint8_t *map = kos_caller_map();
	uint16_t buffer, capacity;
	uint8_t n = 0u, old;
	if (!kos_syscall_block_ok(block, sizeof(*args))) return -KOS_EINVAL;
	buffer = args->buffer;
	capacity = args->capacity;
	/* Only the bytes the origin fills need memory: checked below. */
	if (!capacity || !kos_syscall_buffer_ok(buffer, 0u) ||
	    capacity > (uint16_t)(KOS_USER_BUFFER_END - buffer)) return -KOS_EINVAL;
	if (process_running_pid >= PROCESS_TABLE_SIZE) return -KOS_ENOENT;
	old = process_namespace_open();
	do { spelling[n] = PROCESS_NS(process_running_pid)[128u+n]; } while (spelling[n++]);
	kos_map_data6(old);
	if (n == 1u) return -KOS_ENOENT;
	if (n > capacity) return -KOS_EINVAL;
	if (map[buffer >> 13] < KOS_DAT_SRAM_FIRST ||
	    map[(buffer + n - 1u) >> 13] < KOS_DAT_SRAM_FIRST) return -KOS_EFAULT;
	kos_driver_copy(0, (uint16_t)spelling, map, buffer, n);
	return n-1u;
}

/** Service selectors distinguish user blocks, stable stack requests and
 * raw slot identities. Only namespace operations displace DATA6. */
int kos_process_service(uint8_t selector, uint16_t argument)
{
	uint8_t pid = (uint8_t)argument, old, i = 0;
	char *origin;
	switch (selector) {
	case KOS_SERVICE_CHOOSE: return choose();
	case KOS_SERVICE_INPUT:
		if (leaving == SAVING && !until(leave_at)) {
			leaving = ENDING;
			mark(NONE);
		}
		input_tick(pid);
		return 0;
	case KOS_SERVICE_PUBLISH: return publish((const struct process_child *)argument);
	case KOS_SERVICE_FINISH: return finish(pid);
	case KOS_SYSCALL_WAIT: return wait_request(argument);
	case KOS_SYSCALL_EXEC_ORIGIN: return origin_query(argument);
	case KOS_SERVICE_ORIGIN_SET:
	case KOS_SERVICE_RT_RELEASE_PROCESS:
		if (argument >= PROCESS_TABLE_SIZE) return -KOS_EINVAL;
		old = process_namespace_open();
		origin = PROCESS_NS(pid) + 128;
		if (selector == KOS_SERVICE_ORIGIN_SET) {
			do { origin[i] = VFS_WS_IN_B[i]; } while (origin[i++]);
		} else *origin = 0;
		kos_map_data6(old);
		return 0;
	default: return -KOS_EINVAL;
	}
}
