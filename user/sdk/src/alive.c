#include "kos.h"
#include "kos_internal.h"

int kos_alive(const struct kos_pid *id)
{
	if (!id) return -KOS_EINVAL;
	kos_scratch.wait.id = *id;
	kos_scratch.wait.operation = KOS_WAIT_ALIVE;
	return kos_syscall(KOS_SYSCALL_WAIT, &kos_scratch);
}
