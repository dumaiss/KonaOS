/**
 * shm.c: whole-page publication wrappers. A separate archive member, so only
 * programs that share pages link it. Contracts are in kos/xmem.h.
 */

#include "kos.h"
#include "kos_internal.h"

/**
 * Marshal one publication request through shared scratch. The kernel checks
 * the borrowed string and source. Return its result or a negative errno.
 */
static int name_call(unsigned char op, const char *name, unsigned int source)
{
	kos_scratch.xmem_name.op = op;
	kos_scratch.xmem_name.reserved = 0u;
	kos_scratch.xmem_name.name = (unsigned int)name;
	kos_scratch.xmem_name.source = source;
	return kos_syscall(KOS_SYSCALL_XMEM_NAME, &kos_scratch);
}

/** Name one initialized whole page. See kos/xmem.h. */
int xpublish(const char *name, unsigned int source)
{
	return name_call(KOS_XMEM_NAME_PUBLISH, name, source);
}

/** Acquire the page published under a name. See kos/xmem.h. */
int xopen(const char *name)
{
	return name_call(KOS_XMEM_NAME_OPEN, name, 0u);
}

/** Remove the source's name. See kos/xmem.h. */
int xwithdraw(const char *name, unsigned int source)
{
	return name_call(KOS_XMEM_NAME_WITHDRAW, name, source);
}
