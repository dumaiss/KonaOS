#include "kos.h"
#include "kos_internal.h"

int kos_notify(const struct kos_pid *id, uint8_t bits)
{
	if (!id) return -KOS_EINVAL;
	kos_scratch.notify_mask.id = *id;
	kos_scratch.notify_mask.operation = KOS_WAIT_NOTIFY_MASK;
	kos_scratch.notify_mask.bits = bits;
	return kos_syscall(KOS_SYSCALL_WAIT, &kos_scratch);
}
