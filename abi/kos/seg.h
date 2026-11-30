/* KonaOS native segment ABI (public native ABI).
 *
 * A EXE v2 container declares zero or more auxiliary segments in its
 * segment table (architecture 6.7).  A `DATA` segment becomes an
 * extended-memory object owned by the process (4.8): the loader places
 * it before the program runs, `SYS_SEG_INFO` names it and returns the
 * object handle, and the contents are read and written with the
 * ABI's kos/xmem.h calls.  A `FAR_CODE` segment (7.2) is linked at
 * `8000h`, loaded into the aperture slice of an auxiliary bank and
 * executed in place through the mode-10 aperture: the loader places one
 * far-code segment per auxiliary bank, the code is `8000h` when the
 * aperture is opened onto it, and a far call is an ordinary `CALL` while
 * the aperture is open.  It has no handle; `SYS_SEG_MAP` returns the
 * aperture token.
 *
 *   SYS_SEG_INFO  a segment's logical size, kind and load state
 *   SYS_SEG_MAP   the aperture token of a FAR_CODE segment
 *
 * Segment ids are the container's table ids: 1..segment_count, in table
 * order.  An id outside the container, or a segment of another process,
 * is refused: the table is the calling process's own.
 *
 * The text above is the Zephyr-80 Mk1 board's.  On the Mk2 board
 * (`KOS_BOARD_MK2`, docs/abi.md section 8.3) every segment is an
 * extended-memory object of its own pages, holding the segment from its
 * first byte, and has an object handle.  A `CODE` segment is linked at the
 * base of a CODE zone and the loader prepares its one view there; a
 * `DATA` segment is an unbound blob or linked at the base of a DATA zone.
 * `SYS_SEG_INFO` returns the 12-byte record below; there is no far code,
 * and `27h` (the Mk1 `SYS_SEG_MAP`) is unassigned (KOS_ENOSYS).
 */

#ifndef KOS_SEG_H
#define KOS_SEG_H

#include "kos/types.h"
#include "kos/errno.h"

/* --- native syscall numbers (docs/abi.md section 8.2) -------------------- */

#define KOS_SYSCALL_SEG_INFO 0x26u
#if !defined(KOS_BOARD_MK2)
#define KOS_SYSCALL_SEG_MAP  0x27u
#endif

/* --- segment kinds ------------------------------------------------------ */

/* A container's kinds: data becomes a process-owned extended-memory
 * object reached by handle; Mk1 far code is linked at 8000h and executed
 * in place through the aperture. */
#define KOS_SEG_KIND_DATA     2u
#if !defined(KOS_BOARD_MK2)
#define KOS_SEG_KIND_FAR_CODE 1u
#else
/* Mk2: code linked at its CODE zone's base, shown there by its view. */
#define KOS_SEG_KIND_CODE     3u
#endif

/* --- load states -------------------------------------------------------- */

/* Every segment of the running process's container is placed by the
 * loader or the whole exec fails, so a live segment reports LOADED. */
#define KOS_SEG_STATE_LOADED 1u

/* SYS_SEG_INFO 26h {segment:u8, reserved:u8, buffer:u16}
 *   -> the 8-byte record below (Mk2: 12 bytes) at `buffer`, HL = 0.
 *
 * `segment` is the container id (1..count).  `handle` is the
 * extended-memory handle of a `DATA` segment, for SYS_XMEM_READ /
 * SYS_XMEM_WRITE; a `FAR_CODE` segment has none and reports 0.  `flags`
 * is the segment's KOS_XMEM_FLAG_* set: a `DATA` segment that asked for
 * the aperture (the container row's `EXE_SEG_FLAG_MAPPABLE`) reports `KOS_XMEM_FLAG_MAPPABLE` and its handle can be mapped with
 * SYS_XMEM_MAP.  An unknown id, a bad block or a buffer outside the
 * caller window is KOS_EINVAL, and `SYS_XMEM_FREE` refuses the handle (a
 * loader segment is released only at exit). */
#if defined(KOS_BOARD_MK2)
/* Mk2 SYS_SEG_INFO record (12 bytes): every segment's object handle (for
 * SYS_XMEM_READ / SYS_XMEM_WRITE; SYS_XMEM_FREE refuses it), its zone id
 * and the zone's base address (both 0 for an unbound DATA blob), and for
 * a CODE segment the id of the view the loader prepared for it (0 for
 * DATA).  `flags` is 0. */
struct kos_seg_info {
	uint16_t size;   /* image + BSS, the segment's logical size */
	uint8_t  kind;   /* KOS_SEG_KIND_CODE or KOS_SEG_KIND_DATA  */
	uint8_t  state;  /* KOS_SEG_STATE_*                         */
	uint16_t handle; /* the xmem object handle                  */
	uint8_t  zone;   /* zone id 1-4; 0: an unbound blob         */
	uint8_t  view;   /* CODE: its prepared view id; DATA: 0     */
	uint16_t base;   /* the zone's base address; blob: 0        */
	uint16_t flags;  /* 0                                       */
};
#else
struct kos_seg_info {
	uint16_t size;   /* image + BSS, the segment's logical size */
	uint8_t  kind;   /* KOS_SEG_KIND_*                          */
	uint8_t  state;  /* KOS_SEG_STATE_*                         */
	uint16_t handle; /* DATA: the xmem object handle; else 0    */
	uint16_t flags;  /* KOS_XMEM_FLAG_* of the segment, 0 = none */
};
#endif

struct kos_seg_info_args {
	uint8_t  segment;
	uint8_t  reserved;
	uint16_t buffer;
};

#if !defined(KOS_BOARD_MK2)
/* SYS_SEG_MAP 27h {segment:u8, reserved:u8}
 *   -> HL = the aperture token (>= 1) that opens the mode-10 aperture
 *      onto this FAR_CODE segment.
 *
 * Only the calling process's own `FAR_CODE` segments have a token: an
 * unknown id, a `DATA` segment's id (it is reached by handle, not mapped)
 * or a bad block is KOS_EINVAL.  The segment is always at `8000h`, so no
 * address is returned; the token keeps the caller's own bank field and
 * selects P = 7 - bank with the segment's application bank 0-5, so a
 * token never names bank 6 or bank 7.  The SDK opens the aperture with
 * it (`farcall`) and restores the previous latch. */
struct kos_seg_map_args {
	uint8_t segment;
	uint8_t reserved;
};
#endif

#if defined(__SDCC) && defined(KOS_BOARD_MK2)
_Static_assert(sizeof(struct kos_seg_info) == 12,
	       "Mk2 seg info record must be 12 packed bytes");
_Static_assert(__builtin_offsetof(struct kos_seg_info, zone) == 6 &&
	       __builtin_offsetof(struct kos_seg_info, view) == 7 &&
	       __builtin_offsetof(struct kos_seg_info, base) == 8 &&
	       __builtin_offsetof(struct kos_seg_info, flags) == 10,
	       "Mk2 seg info zone, view, base, flags");
#elif defined(__SDCC)
_Static_assert(sizeof(struct kos_seg_info) == 8,
	       "seg info record must be 8 packed bytes");
_Static_assert(sizeof(struct kos_seg_info_args) == 4,
	       "seg info block must be 4 packed bytes");
_Static_assert(sizeof(struct kos_seg_map_args) == 2,
	       "seg map block must be 2 packed bytes");
_Static_assert(__builtin_offsetof(struct kos_seg_info, size) == 0,
	       "seg info size is the first word");
_Static_assert(__builtin_offsetof(struct kos_seg_info, kind) == 2,
	       "seg info kind follows the size");
_Static_assert(__builtin_offsetof(struct kos_seg_info, state) == 3,
	       "seg info state follows the kind");
_Static_assert(__builtin_offsetof(struct kos_seg_info, handle) == 4,
	       "seg info handle follows the state");
_Static_assert(__builtin_offsetof(struct kos_seg_info_args, buffer) == 2,
	       "seg info buffer is the second word");
#endif

#endif /* KOS_SEG_H */
