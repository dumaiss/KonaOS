/* KonaOS libkos: views of extended-memory objects, Zephyr-80 Mk2.
 *
 * xview prepares a view (SYS_VIEW_PREPARE) and vfree releases it
 * (SYS_VIEW_RELEASE), both through the shared low-window scratch; opening
 * and closing one is register-only (mk2/viewgate.asm). */

#include "kos.h"
#include "kos_internal.h"

int xview(unsigned int handle, unsigned long offset, unsigned int length,
	  unsigned char zone, struct kview *v)
{
	int id;

	if (v == (struct kview *)0 || (unsigned char)(offset >> 24) != 0u) {
		return -KOS_EINVAL;
	}
	kos_scratch.view_prepare.handle = handle;
	kos_scratch.view_prepare.offset = (unsigned int)offset;
	kos_scratch.view_prepare.offset_high = (unsigned char)(offset >> 16);
	kos_scratch.view_prepare.zone = zone;
	kos_scratch.view_prepare.length = length;
	kos_scratch.view_prepare.address = 0u;
	kos_scratch.view_prepare.span = 0u;
	id = kos_ipc_raw(KOS_SYSCALL_VIEW_PREPARE, &kos_scratch.view_prepare);
	if (id < 0) {
		return id;
	}
	v->id = (unsigned char)id;
	v->zone = zone;
	v->ptr = (void *)kos_scratch.view_prepare.address;
	v->length = kos_scratch.view_prepare.span;
	return 0;
}

int vfree(struct kview *v)
{
	int result;

	kos_scratch.view_release.view = v->id;
	kos_scratch.view_release.reserved = 0u;
	result = kos_ipc_raw(KOS_SYSCALL_VIEW_RELEASE,
			     &kos_scratch.view_release);
	if (result == 0) {
		v->id = 0u;
	}
	return result;
}
