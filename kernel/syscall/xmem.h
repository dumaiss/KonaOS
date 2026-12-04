/* KonaOS extended-memory syscall drivers (kernel-private interface).
 *
 * The stable numbers and packed argument blocks are the public native ABI
 * (abi/kos/xmem.h, abi/kos/seg.h); this header is the private seam between
 * the syscall dispatcher (kernel/syscall.c), the driver bodies
 * (kernel/syscall/xmem.c) and the process teardown that releases a pid's
 * objects (kernel/process/process.c).
 */

#ifndef KONAOS_KERNEL_SYSCALL_XMEM_H
#define KONAOS_KERNEL_SYSCALL_XMEM_H

#include "kos/types.h"
#include "kos/xmem.h"

/* The extended-memory family bodies (20h-27h).  `block` is the raw
 * argument-block pointer from the register ABI. */
void kos_xmem_dispatch(uint8_t number, uint16_t block);

/* Create a loader-owned segment object for the selected process. The
 * page-list contract and failure codes are specified below. */
/* Mk2: the segment (`kind` EXE_SEG_KIND_CODE or _DATA, `zone` its row's
 * zone id, 0 for an unbound blob) is an object of its own pages holding
 * it from offset 0, a bound segment's zone base; `size` is its image +
 * BSS.  The pages are written to `pages` (at least eight bytes), which
 * must be common or stack memory (the caller is in another cold set).
 * The same codes; nothing is held on failure. */
int kos_xmem_segment_alloc(uint8_t pid, uint8_t id, uint8_t kind,
			   uint8_t zone, uint16_t size, uint8_t *pages);

/* The view of `pid`'s CODE segment `id` (kernel/process/exec.c, once per
 * CODE row after every segment is loaded): one view record showing the
 * segment's pages in its CODE zone, the zone's own pages past its end,
 * pinned open and CODE (kernel/memory/mk2/view.h KOS_VIEW_CODE) until the
 * process is released.  Returns the view id, -KOS_EINVAL (no such CODE
 * segment, or it does not fit its CODE zone) or -KOS_ENOSPC (no free
 * view record); nothing is held on failure. */
int kos_xmem_code_view(uint8_t pid, uint8_t id);

/* The SRAM page behind page `page` of `pid`'s live object `handle`, or 0
 * when the handle names none of its objects or the page is past the
 * object's end (SYS_PERSONALITY's record check). */
uint8_t kos_xmem_page(uint16_t handle, uint8_t page, uint8_t pid);

/* SYS_PERSONALITY 0Fh (abi/kos/xmem.h, kernel/syscall/personality.c): a
 * refused block returns its error; an accepted one never returns. */
void kos_personality_enter(uint16_t block);

/* Release every object `pid` owns.  Called by process teardown after the
 * process's handles are unbound (architecture 4.10/4.8): exit releases
 * everything, and a suspended parent's objects stay untouched. */
void kos_xmem_release_process(uint8_t pid);

#endif /* KONAOS_KERNEL_SYSCALL_XMEM_H */
