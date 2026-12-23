#include "kos_internal.h"

/** Stage one destination block. The nucleus checks the caller's mapping. */
int kos_exec_origin(char *buffer, uint16_t capacity)
{
	kos_scratch.exec_origin.buffer = (uint16_t)buffer;
	kos_scratch.exec_origin.capacity = capacity;
	return kos_syscall(KOS_SYSCALL_EXEC_ORIGIN, &kos_scratch.exec_origin);
}
