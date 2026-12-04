/* KonaOS libkos: xload, the ordinary whole-file loader.
 *
 * stat supplies the size, one xalloc owns the bytes, and a static 512-byte
 * buffer feeds xwrite. Files above 32 KiB are refused before allocation;
 * larger inputs can be streamed with open/read/xwrite. Every failure releases
 * the file handle and object. A failed load leaves no resource behind.
 */

#include "kos.h"

/* The largest file `xload` takes, and the chunk the plain path moves. */
#define XLOAD_PLAIN_MAX    0x8000u /* 32 KiB: a whole object      */
#define XLOAD_CHUNK        512u

/* Static, not on the stack: a program's default stack is 256 bytes. */
static unsigned char xload_buffer[XLOAD_CHUNK];

#define XLOAD_FLAGS        KOS_XMEM_FLAG_NONE

static int xload_fill_plain(int object, int file, unsigned int size)
{
	unsigned int offset = 0u;

	while (offset < size) {
		unsigned int chunk = size - offset;
		int count;
		int written;

		if (chunk > XLOAD_CHUNK) {
			chunk = XLOAD_CHUNK;
		}
		count = read((unsigned int)file, xload_buffer, chunk);
		if (count <= 0) {
			return (count < 0) ? count : -KOS_EINVAL;
		}
		written = xwrite((unsigned int)object, offset, xload_buffer,
				 (unsigned int)count);
		if (written != count) {
			return (written < 0) ? written : -KOS_EINVAL;
		}
		offset += (unsigned int)count;
	}
	return 0;
}

int xload(const char *path, unsigned int flags)
{
	struct kfs_stat info;
	unsigned int limit;
	int file;
	int object;
	int result;

	if ((flags & ~XLOAD_FLAGS) != 0u) {
		return -KOS_EINVAL;
	}
	limit = XLOAD_PLAIN_MAX;
	result = stat(path, &info);
	if (result != 0) {
		return result;
	}
	if (info.size == 0ul) {
		return -KOS_EINVAL;
	}
	if (info.size > (uint32_t)limit) {
		return -KOS_ENOSPC;
	}
	object = xalloc((unsigned int)info.size, flags);
	if (object < 0) {
		return object;
	}
	file = open(path, KFS_O_READ);
	if (file < 0) {
		(void)xfree((unsigned int)object);
		return file;
	}
	{
		result = xload_fill_plain(object, file,
					  (unsigned int)info.size);
	}
	(void)close((unsigned int)file);
	if (result != 0) {
		(void)xfree((unsigned int)object);
		return result;
	}
	return object;
}
