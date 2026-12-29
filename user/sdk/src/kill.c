/* End another program. A separate member, since few programs need it. */
#include "kos.h"
#include "kos_internal.h"

int kos_kill(const struct kos_pid *id)
{
	if (!id) return -KOS_EINVAL;
	kos_scratch.wait.id = *id;
	kos_scratch.wait.operation = KOS_WAIT_KILL;
	return kos_syscall(KOS_SYSCALL_WAIT, &kos_scratch);
}
