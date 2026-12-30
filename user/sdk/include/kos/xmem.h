/**
 * xmem.h: SDK implementation/contracts. Public declarations own
 * caller-facing behavior; definitions document local state and ordering.
 */

#ifndef KOS_SDK_XMEM_H
#define KOS_SDK_XMEM_H

#include "kos/types.h"
#include "kos/xmem.h"

/**
 * A process has 32 local slots for runtime objects, segments and acquired
 * publications. Names provide access across processes. Equal numeric handles
 * resolve independently in each process.
 * Allocate undefined-content process-owned object using shared scratch; size
 * counts bytes or8KiB units under UNITS. Return positive handle or negative
 * errno; EINVAL bad zero/flags, ENOSPC exhausted size/pages/table. Caller
 * releases runtime object with xfree after closing views; rounded capacity
 * differs from request.
 */
int xalloc(unsigned int size, unsigned int flags);

/**
 * Release owned runtime object. Return 0 or negative EINVAL for
 * invalid/stale/segment handle, EBUSY while any referring view is open. EBUSY
 * preserves ownership, acquisitions and descriptors. Success invalidates closed prepared views
 * before freeing pages; generations wrap, no permanent uniqueness guarantee.
 * On a handle from xopen, release one acquisition. EBUSY then applies only to
 * the caller's last one. Freeing a published source removes its name, while
 * acquisitions by xopen keep the page.
 */
int xfree(unsigned int handle);

/**
 * Copy between owned object at24-bit offset and current mapped caller buffer
 * through shared scratch; return transferred count or negative errno. High
 * byte rejects EINVAL locally; kernel bounds against ALLOCATED page capacity,
 * not requested logical bytes. length0 can use exact end and ignore buffer.
 * Source/destination bytes remain accessible for call; no alias/atomicity
 * guarantee.
 */
int xread(unsigned int handle, unsigned long offset, void *buffer,
		  unsigned int length);
/**
 * Copy between owned object at24-bit offset and current mapped caller buffer
 * through shared scratch; return transferred count or negative errno. High
 * byte rejects EINVAL locally; kernel bounds against ALLOCATED page capacity,
 * not requested logical bytes. length0 can use exact end and ignore buffer.
 * Source/destination bytes remain accessible for call; no alias/atomicity
 * guarantee.
 */
int xwrite(unsigned int handle, unsigned long offset,
		   const void *buffer, unsigned int length);

/**
 * Require nonnull writable info record, else EINVAL; invoke INFO using
 * shared scratch. Return0 or negative syscall result. Reports
 * requested/rounded capacity in bytes or UNITS, no object ownership transfer.
 * Type is KOS_XMEM_TYPE_SHARED for a handle from xopen, and stays RUNTIME for
 * a published source.
 */
int xinfo(unsigned int handle, struct kos_xmem_info *out);

/**
 * Publish the caller's object under a name so that other processes can xopen
 * the same physical page. No bytes are copied. Source must come from
 * xalloc(8192, 0). Write all 8192 bytes first: every byte becomes visible to
 * every process that opens the name, and each can also write it. The kernel
 * provides no permission or concurrency control and promises nothing about
 * the contents if a publisher fails partway through an update.
 *
 * A name is one to eight ASCII letters, digits, underscores or dots. Letters
 * compare without case. The string is borrowed for the call.
 *
 * The name goes when the publisher withdraws it, frees the source or exits.
 * Acquisitions survive, so a later publication under the same name can be a
 * different page. Names and handles can be reused.
 *
 * Return 0 or a negative errno: EINVAL for a bad name or source, EEXIST when
 * the name is in use, EBUSY when the source already has a publication or a
 * withdrawn one has not drained, ENOSPC when no room is left. There are 16
 * publication slots. Publishing uses only the source object. This call, xopen and xwithdraw give EBUSY in an event handler.
 */
int xpublish(const char *name, unsigned int source);
/**
 * Acquire the page published under a name. Return a positive handle or a
 * negative errno: ENOENT for no such name, EINVAL for a bad one, ENOSPC after
 * 255 acquisitions or when the first open lacks a local object slot or
 * storage, EBUSY in an event handler. The handle works with xread,
 * xwrite, xinfo and xview. It cannot be published or used by personality.
 * It belongs to this process and is not inherited by a child, which opens the
 * name itself. While the caller holds an acquisition, repeated opens of
 * that publication return its live handle. Each successful open requires
 * one successful xfree. A failed release consumes no acquisition. After
 * final release discard the handle. Exit releases what remains.
 */
int xopen(const char *name);
/**
 * Remove the name published for source. Acquisitions stay valid. Return 0 or
 * a negative errno: ENOENT for no such name, EINVAL for a bad name or source
 * or when the name belongs to another object, EBUSY in an event handler.
 */
int xwithdraw(const char *name, unsigned int source);

/**
 * Stage borrowed8page list/count/entry through shared scratch for one-way
 * takeover. Kernel validates before DI; accepted call abandons KonaOS and
 * never returns, refusal is negative error. Stop/reset requests may be ignored
 * failures, so do not infer every source/hardware device is acknowledged
 * quiescent. Prepare display before takeover; no returning bridge.
 */
int personality(const struct kos_personality_page *pages, unsigned char count,
		unsigned int entry);

/**
 * Store the physical page numbers of eight owned object pages, without a
 * takeover. Code that runs after personality() can reach pages outside its
 * map with them. They stay right while the objects exist. Return the first
 * page of the running KonaOS image, 0 when no boot loader started it, or
 * -KOS_EINVAL for a bad list.
 */
int personality_pages(const struct kos_personality_page *pages,
		      unsigned char *physical);

/**
 * Caller-owned DATA-view descriptor borrowing object and kernel prepared id.
 * ptr/length describe prepared span, valid to access only while opened on top
 * of zone. xview does not activate; vfree clears ONLY id on success, retaining
 * stale other fields. Object,descriptor and each mapping activation have
 * distinct lifetimes.
 */
struct kview {
	unsigned char id;
	unsigned char zone;
	void *ptr;
	unsigned int length;
};

/**
 * Require nonnull writable v and offset high24..31 zero, else EINVAL without
 * output. Stage PREPARE through shared scratch, copy id/zone/address/span only
 * on nonnegative id, return0. Own prepared descriptor until vfree/object
 * free/exit; it does NOT map or activate it. Object, descriptor and activation
 * lifetimes are distinct.
 */
int xview(unsigned int handle, unsigned long offset, unsigned int length,
	  unsigned char zone, struct kview *v);
/**
 * Require nonnull prepared-view descriptor pointer. RST28 opens DATA view or
 * closes zone top, restoring predecessor/home map; return0 or negative
 * EINVAL/EBUSY. ptr valid for object span only while that view is top; caller
 * code/stack/data used across transition must remain mapped. Does not
 * allocate/free object or descriptor.
 */
int vopen(const struct kview *v);
/**
 * Require nonnull prepared-view descriptor pointer. RST28 opens DATA view or
 * closes zone top, restoring predecessor/home map; return0 or negative
 * EINVAL/EBUSY. ptr valid for object span only while that view is top; caller
 * code/stack/data used across transition must remain mapped. Does not
 * allocate/free object or descriptor.
 */
int vclose(const struct kview *v);
/**
 * Require nonnull top/v prepared descriptors for same DATA zone. Atomically
 * replace top mapping with v via RST28; return0 or negative error, refusal
 * preserves mapping. Caller code/stack must survive map change; descriptor
 * lifetime unchanged, old top becomes closed on success.
 */
int vreplace(const struct kview *top, const struct kview *v);
/**
 * Require nonnull accessible v (not checked), release v.id through shared
 * scratch. On exact0 clear ONLY id; ptr/zone/length remain stale. On refusal
 * retain id. Return result; close an open DATA view first, loader CODE
 * descriptors are pinned. Serialized scratch use required.
 */
int vfree(struct kview *v);

#endif /* KOS_SDK_XMEM_H */
