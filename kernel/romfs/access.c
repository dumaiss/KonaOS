/*
 * KonaOS ROMFS kernel reader. romfs_init validates the entire
 * recovery-store header and directory before publication. Reads resolve 8 KiB
 * ROM pages through the nucleus copy windows directly to the destination.
 * Offset arithmetic is checked before narrowing; repeated subtraction avoids
 * 32-bit division helpers. rom_access_copy fills bounded nucleus staging for
 * boot diagnostics and directory parsing. The DATA-only resource wrappers
 * retain their name-resolution, 16-bit size and bounds contract.
 */

#include "kernel/romfs/placement.h"
#include "kos/errno.h"
#include "kernel/syscall/rt.h"
#include "romfs.h"

#include "kernel/lib/name.h"
#include "kernel/memory/pages.h"

/**
 * Serialized ROMFS-owned staging bytes, overwritten by next
 * directory/diagnostic access; pointers must not escape across another reader
 * call.
 */
uint8_t rom_access_staging[ROMFS_STAGING_SIZE];

/**
 * Copy borrowed nonnull req from one recovery page, counted from the start of the image, to
 * serialized rom_access_staging. Require 1..ROMFS_STAGING_SIZE bytes wholly
 * inside the selected 8 KiB page. Return positive KOS_EINVAL on refusal and
 * zero on success. The raw copy leaves the requested ROM page selected in
 * the serialized source window. The request and staging remain visible, and
 * the next access overwrites staging.
 */
uint8_t rom_access_copy(const struct rom_access_req *req)
{
	struct kos_page_copy_req copy;

	if (req == (const struct rom_access_req *)0 || req->length == 0u ||
	    req->length > ROMFS_STAGING_SIZE ||
	    req->page < KOS_ROMFS_FIRST_PAGE ||
	    req->page >= KOS_ROMFS_FIRST_PAGE + KOS_ROMFS_PAGE_COUNT ||
	    req->offset >= KOS_ROMFS_WINDOW_SIZE ||
	    req->length > (uint16_t)(KOS_ROMFS_WINDOW_SIZE - req->offset)) {
		return (uint8_t)KOS_EINVAL;
	}
	copy.flags = KOS_PAGE_COPY_DST_DIRECT;
	copy.src_page = (uint8_t)(kos_image_first + req->page);
	copy.dst_page = 0u;
	copy.src = req->offset;
	copy.dst = (uint16_t)rom_access_staging;
	copy.length = req->length;
	kos_page_copy(&copy);
	return 0u;
}


int kos_romfs_init(void)
{
	return kos_romfs_invoke(KOS_ROMFS_INIT, 0u);
}

int kos_romfs_lookup(const char *name, romfs_file_t *out)
{
	struct kos_romfs_request request;
	romfs_file_t entry;
	char saved[ROMFS_NAME_SIZE];
	uint8_t i = 0u;
	int result;

	if (name == (const char *)0 || out == (romfs_file_t *)0) {
		return -KOS_EINVAL;
	}
	do {
		saved[i] = name[i];
		if (saved[i++] == '\0') {
			request.name = saved;
			request.entry = &entry;
			result = kos_romfs_invoke(KOS_ROMFS_LOOKUP, (uint16_t)&request);
			if (result == 0) {
				*out = entry;
			}
			return result;
		}
	} while (i < sizeof(saved));
	return -KOS_ENOENT;
}

int kos_romfs_entry(uint16_t index, romfs_file_t *out, char *name, uint16_t capacity)
{
	struct kos_romfs_request request;
	romfs_file_t entry;
	char saved[ROMFS_NAME_SIZE];
	int result;

	if (out == (romfs_file_t *)0) {
		return -KOS_ENOENT;
	}
	request.address = index;
	request.entry = &entry;
	request.name_out = saved;
	request.length = (name == (char *)0) ? 0u :
		(capacity < sizeof(saved) ? capacity : sizeof(saved));
	result = kos_romfs_invoke(KOS_ROMFS_ENTRY, (uint16_t)&request);
	if (result == 0) {
		*out = entry;
		if (request.length != 0u) {
			uint8_t i = 0u;
			while ((name[i] = saved[i]) != '\0') {
				++i;
			}
		}
	}
	return result;
}
