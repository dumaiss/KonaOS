/* KonaOS libkos: extended-memory wrappers.
 * Argument blocks use the shared low-window scratch union and raw gate;
 * view.c and mk2/viewgate.asm implement views.
 */

#include "kos.h"
#include "kos_internal.h"

int xalloc(unsigned int size, unsigned int flags)
{
	kos_scratch.xmem_alloc.size = size;
	kos_scratch.xmem_alloc.flags = flags;
	return kos_ipc_raw(KOS_SYSCALL_XMEM_ALLOC,
			   &kos_scratch.xmem_alloc);
}

int xfree(unsigned int handle)
{
	kos_scratch.xmem_free.handle = handle;
	return kos_ipc_raw(KOS_SYSCALL_XMEM_FREE, &kos_scratch.xmem_free);
}

static int zxmem_io(unsigned char number, unsigned int handle,
		    unsigned long offset, const void *buffer,
		    unsigned int length)
{
	if ((unsigned char)(offset >> 24) != 0u) {
		return -KOS_EINVAL;
	}
	kos_scratch.xmem_io.handle = handle;
	kos_scratch.xmem_io.offset = (unsigned int)offset;
	kos_scratch.xmem_io.buffer = (unsigned int)buffer;
	kos_scratch.xmem_io.length = length;
	kos_scratch.xmem_io.offset_high = (unsigned char)(offset >> 16);
	kos_scratch.xmem_io.reserved = 0u;
	return kos_ipc_raw(number, &kos_scratch.xmem_io);
}

int xread(unsigned int handle, unsigned long offset, void *buffer,
		  unsigned int length)
{
	return zxmem_io(KOS_SYSCALL_XMEM_READ, handle, offset, buffer,
			length);
}

int xwrite(unsigned int handle, unsigned long offset,
		   const void *buffer, unsigned int length)
{
	return zxmem_io(KOS_SYSCALL_XMEM_WRITE, handle, offset, buffer,
			length);
}

int xinfo(unsigned int handle, struct kos_xmem_info *out)
{
	if (out == (struct kos_xmem_info *)0) {
		return -KOS_EINVAL;
	}
	kos_scratch.xmem_info.handle = handle;
	kos_scratch.xmem_info.buffer = (unsigned int)out;
	return kos_ipc_raw(KOS_SYSCALL_XMEM_INFO, &kos_scratch.xmem_info);
}
