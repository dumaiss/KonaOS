#include "kos.h"
#include "kos_internal.h"

int kos_self(struct kos_pid *id)
{
	int rc;

	if (!id) return -KOS_EINVAL;
	kos_scratch.wait.operation = KOS_WAIT_SELF;
	rc = kos_syscall(KOS_SYSCALL_WAIT, &kos_scratch);
	if (!rc) *id = kos_scratch.wait.id;
	return rc;
}
