/* Test-only required driver for the terminal initialization refusal. */

#include "driver.h"
#include "kos/errno.h"

/** Provide a valid unpublished endpoint for the normal checked container. */
int16_t init_fail_dispatch(struct kos_ipc_frame *frame)
{
	(void)frame;
	return -KOS_ENOSYS;
}

/** Refuse initialization after the loader has registered the endpoint. */
uint8_t init_fail_init(const struct driver_boot *boot)
{
	(void)boot;
	return 1u;
}
