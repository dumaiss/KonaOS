/* KonaOS libkos: segment descriptions and blob lookup.
 * Argument blocks use the shared low-window scratch union and raw gate.
 */

#include "kos.h"
#include "kos_internal.h"

int seginfo(unsigned int segment, struct kos_seg_info *out)
{
	if (segment > 0xFFu || out == (struct kos_seg_info *)0) {
		return -KOS_EINVAL;
	}
	kos_scratch.seg_info.segment = (unsigned char)segment;
	kos_scratch.seg_info.reserved = 0u;
	kos_scratch.seg_info.buffer = (unsigned int)out;
	return kos_ipc_raw(KOS_SYSCALL_SEG_INFO, &kos_scratch.seg_info);
}

/* The n-th unbound DATA row (zone 0), in container id order. */
static int farmap_scan(unsigned int n)
{
	struct kos_seg_info info;
	unsigned int seen = 0u;
	unsigned int id;

	if (n == 0u) {
		return -KOS_EINVAL;
	}
	for (id = 1u; id <= 0xFFu; ++id) {
		if (seginfo(id, &info) != 0) {
			break;
		}
		if (info.kind != KOS_SEG_KIND_DATA || info.zone != 0u) {
			continue;
		}
		if (++seen == n) {
			return (int)info.handle;
		}
	}
	return -KOS_EINVAL;
}


int blob(unsigned int n)
{
	return farmap_scan(n);
}
