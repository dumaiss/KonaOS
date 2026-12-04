/* KonaOS nucleus: the real-time interrupt (architecture 4.12, abi/kos/rt.h).
 * Cold syscall bodies, the boot-time vectors and the release hooks. */

#ifndef KOS_KERNEL_SYSCALL_RT_H
#define KOS_KERNEL_SYSCALL_RT_H

#include "kos/types.h"
#include "memory.h"

/* Initialize the common idle vector. Bootstrap and exec install
 * JP KOS_RT_VECTOR at 0066h in their page-zero images. */
void kos_rt_boot(void);


/* Non-zero while a program owns the routed interrupt. The common
 * vector can be inspected from any mapping without a DAT change. */
#define KOS_RT_ROUTED() \
	(*(volatile const uint16_t *)(KOS_RT_VECTOR + 1u) != KOS_RT_IDLE)

/* Release whatever `pid` holds (process exit and failed-load rollback). */
void kos_rt_release_process(uint8_t pid);

/* SYS_PERSONALITY's teardown: whoever holds the interrupt loses it, the
 * vector goes back to the idle RETN. */
void kos_rt_quiesce(void);

/* SYS_RT_REGISTER / _RELEASE / _INFO bodies. */
void kos_rt_register(uint16_t block);
void kos_rt_release(void);
void kos_rt_info(uint16_t block);

#endif /* KOS_KERNEL_SYSCALL_RT_H */
