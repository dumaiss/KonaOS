/* Asynchronous START of a native image inside one file. */
#include "kos.h"
#include "kos_internal.h"

extern int kos_start_staged(const char *path, const char *args, uint8_t flags,
			    uint8_t output, uint8_t input, struct kos_pid *id);

/** The kernel copies the extent before START returns, so it can live here. */
int kos_start_extent(const char *path, const char *args, uint32_t base,
		     uint32_t length, uint8_t flags, uint8_t output,
		     uint8_t input, struct kos_pid *id)
{
	struct kos_start_extent extent;

	if (flags & KOS_START_EXTENT) return -KOS_EINVAL;
	extent.base = base;
	extent.length = length;
	kos_scratch.start.extent = (uint16_t)&extent;
	return kos_start_staged(path, args, flags | KOS_START_EXTENT, output, input, id);
}
