/* ROMFS operations entered under the loader group's prepared CODE view. */
#include "kernel/romfs/placement.h"
#include "kos/errno.h"
#include "memory.h"

/** Dispatch one ROMFS operation using a stable request and linked reader CODE. */
int kos_romfs_dispatch(uint8_t selector, uint16_t argument)
{
	struct kos_romfs_request *request = (struct kos_romfs_request *)argument;

	switch (selector) {
	case KOS_ROMFS_INIT:
		return romfs_init();
	case KOS_ROMFS_LOOKUP:
		return romfs_lookup_ci(request->name, request->entry);
	case KOS_ROMFS_ENTRY:
		return romfs_entry_at(request->address, request->entry,
				      request->name_out, request->length);
	case KOS_ROMFS_READ:
		if (request->map == (const uint8_t *)0 && request->length != 0u &&
		    request->address < KOS_COMMON_BASE &&
		    (uint32_t)request->address + request->length > KOS_NUCLEUS_END) {
			return -KOS_EINVAL;
		}
		return romfs_read_pages(request->entry, request->offset,
					request->map, request->address, request->length);
	default:
		return -KOS_EINVAL;
	}
}
