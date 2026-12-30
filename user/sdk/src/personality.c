/**
 * personality.c: SDK implementation/contracts. Public declarations own
 * caller-facing behavior; definitions document local state and ordering.
 */

#include "kos.h"
#include "kos_internal.h"

/**
 *  Stage borrowed8page list/count/entry through shared scratch for one-way
 * takeover.
 * @see user/sdk/include/kos/xmem.h for caller contract.
 */
int personality(const struct kos_personality_page *pages, unsigned char count,
		unsigned int entry)
{
	kos_scratch.personality.list = (unsigned int)pages;
	kos_scratch.personality.count = count;
	kos_scratch.personality.operation = KOS_PERSONALITY_ENTER;
	kos_scratch.personality.entry = entry;
	return kos_syscall(KOS_SYSCALL_PERSONALITY,
			   &kos_scratch.personality);
}

/** Resolve one list of pages without a takeover. */
int personality_pages(const struct kos_personality_page *pages,
		      unsigned char *physical)
{
	kos_scratch.personality.list = (unsigned int)pages;
	kos_scratch.personality.count = KOS_PERSONALITY_PAGES;
	kos_scratch.personality.operation = KOS_PERSONALITY_RESOLVE;
	kos_scratch.personality.entry = (unsigned int)physical;
	return kos_syscall(KOS_SYSCALL_PERSONALITY,
			   &kos_scratch.personality);
}
