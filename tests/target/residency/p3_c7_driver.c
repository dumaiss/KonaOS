#include "kos/errno.h"
#include "driver.h"

uint16_t c7_driver_count;

uint8_t c7_driver_init(const struct driver_boot *boot)
{
	(void)boot;
	c7_driver_count = 0x2700u;
	return 0u;
}

/** Channel-call handler: op 0 counts and returns the count, else EINVAL. */
int16_t c7_driver_call(struct kos_request *r)
{
	if (r->op != 0u) {
		return -KOS_EINVAL;
	}
	++c7_driver_count;
	return (int16_t)c7_driver_count;
}
