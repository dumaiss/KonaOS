/*
 * KonaOS VFS part: /system, the ROMFS namespace.
 */
/*
 * The static `/system` namespace over the one ROMFS reader (kernel/romfs),
 * usable before any resident driver exists. Files are opened and read through
 * the ROMFS FILE endpoint in the loader CODE group (kernel/romfs/endpoint.c);
 * this module answers the namespace side: STAT of a name or of the flat root,
 * and enumeration of the directory. The store is read-only, so every
 * mutation is KOS_EROFS (kernel/vfs/router.c).
 */

#include "kernel/vfs/vfs.h"
#include "kernel/syscall/diag.h"

#include "kos/fs.h"
#include "kos/object.h"
#include "kos/protocol.h"
#include "kos/errno.h"
#include "process.h"
#include "kernel/romfs/placement.h"

/**
 * Describe /system-relative rel in st: the flat root is a directory, a name
 * is a file with its ROMFS size. Return 0, EINVAL for a malformed name,
 * ENOENT when absent or EBUSY from the reader.
 */
int vfs_romfs_stat(const char *rel, struct kfs_stat *st)
{
	romfs_file_t romfs;

	st->attributes = 0u;
	st->reserved = 0u;
	st->ctime = KFS_TIME_UNKNOWN;
	st->mtime = KFS_TIME_UNKNOWN;
	if (rel[0] == '\0') {
		st->type = KFS_TYPE_DIR; /* ROMFS is a flat directory */
		st->size = 0u;
		return 0;
	}
	if (rel[0] != '/' || rel[1] == '\0') {
		return -KOS_EINVAL;
	}
	{
		int found = kos_romfs_lookup(&rel[1], &romfs);

		if (found != 0) {
			return found == -KOS_EBUSY ? -KOS_EBUSY : -KOS_ENOENT;
		}
	}
	st->type = KFS_TYPE_FILE;
	st->size = romfs.size;
	return 0;
}

/**
 * Enumerate flat ROMFS directory into caller map using shared staging/path
 * scratch. cookie/count nonnull; caller validates output extent and count
 * initialization. Return 0 or emit error; any directory-reader refusal becomes
 * clean end, update count/cookie after completed rows; copied output persists
 * on later refusal. No FILE token retained.
 */
int vfs_enum_romfs(uint8_t bank, uint16_t *cookie, uint16_t out,
			 uint16_t out_size, uint16_t *count)
{
	char name[ROMFS_NAME_SIZE];
	romfs_file_t file;
	uint16_t slot = 0;

	while (vfs_room(slot, out_size) != 0u) {
		uint16_t length = 0;
		int result = kos_romfs_entry(*cookie, &file, name,
					    ROMFS_NAME_SIZE);

		if (result != 0) {
			return 0; /* end of stream */
		}
		while (name[length] != '\0') {
			++length;
		}
		/*
		 * ROMFS is flat: every entry is a bindable FILE.
		 */
		result = vfs_emit(bank, out, slot, name, length, KOS_TYPE_FILE,
				 0u);
		if (result != 0) {
			return result;
		}
		++*cookie;
		++slot;
		++*count;
	}
	return 0;
}
