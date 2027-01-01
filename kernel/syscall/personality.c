/*
 * KonaOS SYS_PERSONALITY (Zephyr-80, abi/kos/xmem.h, docs/abi.md
 * section 8.4, architecture 2.7.6): the one-way handoff to another
 * machine whose 64 KiB space the program built in its object pages.
 * The service CODE group validates the request and borrows manager CODE/DATA
 * to resolve the object pages. The fixed switch retires the native CODE scope
 * before mapping the takeover pages.
 */

#include "kos/syscall.h"
#include "kos/xmem.h"
#include "kos/errno.h"
#include "kos/ipc.h"
#include "kos/protocol.h"
#include "kos/ksound.h"
#include "process.h"
#include "kernel/memory/pages.h"
#include "kernel/ipc/ipc.h"
#include "kernel/irq/irq_private.h"
#include "kernel/syscall/rt.h"
#include "kernel/syscall/service.h"
#include "kernel/vfs/vfs.h"
#include "kernel/vfs/nucleus_policy.h"

#include "diag.h"
#include "xmem.h"

/**
 * Attempt one synchronous teardown peer call (op, C = object, DE = de) to
 * the named published endpoint. name must
 * be NUL-terminated in at most seven bytes: copy into eight-byte stack rel
 * before the VFS policy call displaces the personality CODE group. Missing endpoint is silently
 * skipped and the call status (ENODEV for an endpoint without a
 * channel-call row) is ignored; no acknowledged device shutdown is
 * promised.
 */
static void personality_call(const char *name, uint8_t op, uint8_t object,
			     uint16_t de)
{
	struct kos_ipc_msg msg;
	char rel[8];
	int endpoint;
	uint8_t i = 0u;

	do {
		rel[i] = name[i];
	} while (name[i++] != '\0');
	endpoint = kos_vfs_invoke(KOS_VFS_POLICY_ENDPOINT, (uint16_t)rel);
	if (endpoint <= 0) {
		return;
	}
	msg.op = op;
	msg.object = object;
	msg.de = de;
	msg.hl = 0u;
	msg.buffer = 0u;
	msg.word = 0u;
	(void)kos_ipc_call((uint8_t)endpoint, &msg);
}

/**
 * Return whether a 16-bit logical address lies in the half-open linked fixed
 * switch byte range. This compares marker addresses; it does not validate the
 * destination instruction stream.
 */
static uint8_t personality_in_switch(uint16_t address)
{
	return (uint8_t)(address >= (uint16_t)kos_personality_switch &&
			 address < (uint16_t)kos_personality_switch_end);
}

/**
 * With operation RESOLVE, store the eight physical page numbers at entry and
 * return the first page of the running KonaOS image, without a takeover.
 * Otherwise validate eight page records and resolve caller-owned SRAM pages before
 * irreversible takeover. Invalid block/list/count/reserved/handle/page or
 * entry push overlap with fixed switch returns EINVAL. After DI, reset RT
 * routing, attempt IOC RT release and sound reset without checking IPC
 * statuses, stop all CTC channels and call fixed switch. Accepted handoff
 * abandons process/object/driver state in place and never returns; no
 * rollback or returning-personality bridge exists.
 *
 * Implementation walkthrough:
 * 1. Validate complete argument/list window and copy list to stack before
 * resolving
 * pages.
 * 2. Resolve all eight caller-owned pages and reserved fields before any teardown.
 * 3. Refuse entry push bytes overlapping fixed switch; this is not general code
 * validation.
 * 4. Begin irreversible handoff: idle RT route, attempt unchecked IPC shutdowns,
 * stop
 * CTC.
 * 5. Fixed switch maps takeover pages and enters entry; process/object state is
 * abandoned.
 */
void kos_personality_enter(uint16_t block)
{
	struct kos_personality_args *args =
		(struct kos_personality_args *)block;
	struct kos_personality_page list[KOS_PERSONALITY_PAGES];
	uint8_t pages[KOS_PERSONALITY_PAGES];
	uint8_t pid = process_current_pid();
	uint8_t resolve;
	uint16_t entry;
	struct kos_xmem_system_request request;

	/* Phase 1: Validate complete argument/list window and copy list to stack before
	 * resolving pages.
	 */
	if (!kos_syscall_block_ok(block, sizeof(*args)) ||
	    args->count != KOS_PERSONALITY_PAGES ||
	    args->operation > KOS_PERSONALITY_RESOLVE ||
	    !kos_syscall_buffer_ok(args->list, (uint16_t)sizeof(list))) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	entry = args->entry;
	resolve = args->operation;
	if (resolve != 0u && !kos_syscall_buffer_ok(entry, KOS_PERSONALITY_PAGES)) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	kos_driver_copy(kos_caller_map(), args->list, (const uint8_t *)0,
			(uint16_t)list, (uint16_t)sizeof(list));
	/* Phase 2: Resolve all eight pages atomically with respect to manager ownership. */
	request.op = KOS_XMEM_MANAGER_PERSONALITY_MAP;
	request.view = pid;
	request.source = (const uint8_t *)list;
	request.buffer = pages;
	{
		int result = kos_xmem_system_invoke(&request);

		if (result != 0) {
			kos_syscall_error((uint8_t)-result);
			return;
		}
	}
	/* RESOLVE only tells what the takeover would map, and changes nothing. */
	if (resolve != 0u) {
		kos_driver_copy((const uint8_t *)0, (uint16_t)pages,
				kos_caller_map(), entry, KOS_PERSONALITY_PAGES);
		kos_syscall_success(kos_image_first);
		return;
	}
	/* Phase 3: Refuse entry push bytes overlapping fixed switch; this is not general
	 * code validation.
	 */
	if (personality_in_switch((uint16_t)(entry - 2u)) ||
	    personality_in_switch((uint16_t)(entry - 1u))) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	if (!kos_service_can_abandon()) {
		kos_syscall_error(KOS_EBUSY);
		return;
	}

	/* Phase 4: Begin irreversible handoff: idle RT route, attempt unchecked IPC
	 * shutdowns, stop CTC.
	 */
	__asm__("di");
	kos_rt_quiesce();
	personality_call("/ioc", KOS_OP_RELEASE, KIOC_RT_OBJECT, 1u);
	personality_call("/sound", KSOUND_OP_RESET, 0u, 0u);
	platform_ctc_quiesce_all();
	/* Phase 5: Fixed switch maps takeover pages and enters entry; process/object
	 * state is abandoned.
	 */
	kos_service_personality_switch(pages, entry);
}
