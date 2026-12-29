#include "kos.h"
#include "kos_internal.h"

int kos_wait_any(uint8_t input, uint8_t mask, uint16_t ticks, uint8_t flags)
{
	kos_scratch.wait_mask.input = input;
	kos_scratch.wait_mask.mask = mask;
	kos_scratch.wait_mask.ticks = ticks;
	kos_scratch.wait_mask.flags = flags;
	kos_scratch.wait_mask.operation = KOS_WAIT_MASK;
	kos_scratch.wait_mask.reserved = 0;
	return kos_syscall(KOS_SYSCALL_WAIT, &kos_scratch);
}
