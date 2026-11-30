/* KonaOS native extended-memory ABI (public native ABI).
 *
 * Architecture 4.8-7.2: a process allocates process-owned
 * extended-memory objects and reaches their contents three ways: through
 * `read`/`write` copies, through the mode-10 far aperture (mappable
 * objects only), or by never mapping anything and keeping its whole
 * primary bank.
 *
 *   SYS_XMEM_ALLOC  reserve an object, returns an opaque handle
 *   SYS_XMEM_FREE   release it
 *   SYS_XMEM_READ   copy object -> caller buffer
 *   SYS_XMEM_WRITE  copy caller buffer -> object
 *   SYS_XMEM_INFO   logical description (size, flags, type)
 *   SYS_XMEM_MAP    aperture token + address for a mappable object
 *
 * An object is read/write, non-executable and owned by exactly one
 * process; a child inherits none of its parent's objects and exit releases
 * every object after the process's handles are unbound.  The size is
 * rounded up to whole 8 KiB slots and an object is contiguous inside one
 * bank; **placement is never visible through the API** (the bank, the slot
 * and the physical layout are Zephyr-80 implementation details).  The
 * largest object is 32 KiB; a `MAPPABLE` object is at most 16 KiB and
 * lands in the aperture slice.
 *
 * A EXE v2 `DATA` segment is one of these objects with type
 * `KOS_XMEM_TYPE_SEGMENT` (SYS_SEG_INFO names it); it is read and written
 * with this family's calls and released only at exit.  A DATA segment
 * whose container row carried `EXE_SEG_FLAG_MAPPABLE`
 * is mappable: its image was linked at `8000h` and the loader places it
 * in the aperture slice, so a program opens the aperture onto it with
 * `SYS_XMEM_MAP` and uses the C symbols directly.
 *
 * **Contents are undefined.**  Nothing pre-zeroes an object (architecture
 * 4.8): a program that needs zeroes writes them.  Every range
 * (`offset + length` against the allocated size, the caller buffer against
 * its window) is checked before any byte moves; invalid, stale or foreign
 * handles are refused.
 *
 * The aperture (7.2): in mode 10 with a nonzero page field P, the
 * caller's `8000h-BFFFh` names bank 7 - P.  `SYS_XMEM_MAP` returns the
 * **token** - the execution-latch value that opens the aperture onto the
 * object - and the object's address in the aperture (`8000h` for an object
 * in the lower aperture slot, `A000h` in the upper).  The SDK opens the
 * aperture by writing the token to the memory-control port and closes it
 * by restoring the previous latch (the SDK's aperture wrapper).  Tokens
 * exist only for the
 * calling process's own objects, and every object bank maps to a page
 * field of 2..7, so no token ever exposes bank 6 or bank 7.
 *
 * Buffer identity (4.9): a caller address in `8000h-BFFFh` while the
 * caller's saved latch has a nonzero page field names the far bank, not
 * the primary bank - in `read`/`write` copies and in every other syscall
 * that moves caller bytes.  A buffer that would cross the aperture
 * boundary is refused.
 *
 * Argument blocks live in the caller window `0100h-1FFFh`; `read`/`write`
 * buffers and the info record must lie in the caller buffer window
 * `0100h-DFFFh` and are moved only through the checked copy gates.
 *
 * The text above is the Zephyr-80 Mk1 board's.  On the Mk2 board
 * (`KOS_BOARD_MK2`, docs/abi.md section 8.3) the family keeps its
 * numbers, blocks and errors with these differences:
 *
 * - An object is any whole number of 8 KiB units: up to
 *   `KOS_XMEM_MAX_OBJECT` (56 KiB) counted in bytes, or up to
 *   `KOS_XMEM_MAX_UNITS` (16, 128 KiB) with `KOS_XMEM_FLAG_UNITS`, where
 *   `size` counts units.  There are no slots, no placement classes and no
 *   aperture: an object is reached by copies or through views, and
 *   `MAPPABLE` is an unknown flag (KOS_EINVAL).  A loader segment is an
 *   object of its own pages.
 * - `READ`/`WRITE` take a 10-byte block whose offset is 24 bits
 *   (`offset_high` extends `offset`), so any byte of a 128 KiB object is
 *   reachable; one request still moves at most a caller buffer
 *   (`0100h-DFFFh`).
 * - `25h` (the Mk1 `SYS_XMEM_MAP`) is unassigned (KOS_ENOSYS).
 * - Buffer identity: a caller address is resolved through the caller's
 *   current mapping (every open view and running CODE activation), so a
 *   buffer may also straddle a zone's edges.
 * - Views: `SYS_VIEW_PREPARE` checks a range of one of the caller's
 *   objects against one of its declared data zones (docs/exe-format.md)
 *   and returns a **view id**; the same `RST 28h` vector opens and closes
 *   the view (H = KOS_VIEW_OP_OPEN / KOS_VIEW_OP_CLOSE, L = the id),
 *   mapping exactly the zone's pages, and `SYS_VIEW_RELEASE` ends it.  A
 *   prepared view opens and closes any number of times until it is
 *   released.  The numbers are unassigned on the Mk1 board (KOS_ENOSYS).
 */

#ifndef KOS_XMEM_H
#define KOS_XMEM_H

#include "kos/types.h"
#include "kos/errno.h"

/* --- native syscall numbers (docs/abi.md section 8.1) -------------------- */

#define KOS_SYSCALL_XMEM_ALLOC 0x20u
#define KOS_SYSCALL_XMEM_FREE  0x21u
#define KOS_SYSCALL_XMEM_READ  0x22u
#define KOS_SYSCALL_XMEM_WRITE 0x23u
#define KOS_SYSCALL_XMEM_INFO  0x24u
#if !defined(KOS_BOARD_MK2)
#define KOS_SYSCALL_XMEM_MAP   0x25u
#endif

/* --- allocation flags --------------------------------------------------- */

/* Unknown flag bits are KOS_EINVAL. */
#define KOS_XMEM_FLAG_NONE     0x0000u
#if !defined(KOS_BOARD_MK2)
/* Place the object in the aperture slice so `SYS_XMEM_MAP` can open it
 * (at most 16 KiB). */
#define KOS_XMEM_FLAG_MAPPABLE 0x0001u
#endif
/* Mk2: `size` counts 8 KiB units instead of bytes (at most
 * `KOS_XMEM_MAX_UNITS`).  `SYS_XMEM_INFO` reports
 * the same bit and counts `requested` and `allocated` in units.  Mk1
 * refuses the bit like any unknown flag (KOS_EINVAL). */
#define KOS_XMEM_FLAG_UNITS    0x0002u

/* --- geometry (the slot size is documented; placement is not) ----------- */

/* One auxiliary slot; an allocation rounds up to whole slots. */
#define KOS_XMEM_SLOT_SIZE     0x2000u
/* The largest object counted in bytes (Mk2: seven 8 KiB units; Mk1:
 * the four non-aperture data slots of one bank) and, on Mk1, the
 * mode-10 far aperture - `KOS_XMEM_APERTURE_SIZE` bytes at
 * `KOS_XMEM_APERTURE_BASE` while P != 0 - and the largest mappable
 * object (the aperture slice). */
#if defined(KOS_BOARD_MK2)
#define KOS_XMEM_MAX_OBJECT    0xE000u
/* The largest object with `KOS_XMEM_FLAG_UNITS`: sixteen pages. */
#define KOS_XMEM_MAX_UNITS     16u
#else
#define KOS_XMEM_MAX_OBJECT    0x8000u
#define KOS_XMEM_APERTURE_BASE 0x8000u
#define KOS_XMEM_APERTURE_SIZE 0x4000u
#define KOS_XMEM_MAX_MAPPABLE  0x4000u
#endif

/* SYS_XMEM_ALLOC 20h {size:u16, flags:u16} -> HL = handle (>= 1).
 * A zero size, an unknown flag or (Mk1) a mappable size over 16 KiB is
 * KOS_EINVAL; a size over the largest object (in
 * units with `UNITS`), an exhausted object table or a free region without
 * a fitting run is KOS_ENOSPC.  Contents are undefined. */
struct kos_xmem_alloc_args {
	uint16_t size;
	uint16_t flags;
};

/* SYS_XMEM_FREE 21h {handle:u16} -> HL = 0.  A handle that is not live,
 * not this process's, or stale (a reused entry) is KOS_EINVAL, and so is
 * a loader-created `KOS_XMEM_TYPE_SEGMENT` object: a EXE data segment is
 * released only at exit (architecture 4.8). */
struct kos_xmem_free_args {
	uint16_t handle;
};

/* SYS_XMEM_READ 22h / SYS_XMEM_WRITE 23h
 * {handle:u16, offset:u16, buffer:u16, length:u16
 *  [Mk2: offset_high:u8, reserved:u8]} -> HL = bytes moved.
 * The transfer is between the object and the caller's buffer at `buffer`
 * (its bank follows the buffer-identity rule above).  On Mk2 the block is
 * 10 bytes and the object offset is `offset_high << 16 | offset`.  A bad
 * block or handle, a nonzero reserved byte, an offset/length outside the
 * object or a buffer outside the caller window is KOS_EINVAL, refused
 * before any byte moves; a copy-gate failure is KOS_EFAULT. */
struct kos_xmem_io_args {
	uint16_t handle;
	uint16_t offset;
	uint16_t buffer;
	uint16_t length;
#if defined(KOS_BOARD_MK2)
	uint8_t  offset_high;
	uint8_t  reserved;
#endif
};

/* SYS_XMEM_INFO 24h {handle:u16, buffer:u16} -> the 8-byte record below at
 * `buffer`, HL = 0.  Never reports a bank or slot. */
struct kos_xmem_info {
	uint16_t requested; /* bytes asked for at allocation (UNITS: units) */
	uint16_t allocated; /* bytes reserved, whole slots (UNITS: units)   */
	uint16_t flags;     /* KOS_XMEM_FLAG_*               */
	uint8_t  type;      /* KOS_XMEM_TYPE_*               */
	uint8_t  reserved;
};

#define KOS_XMEM_TYPE_RUNTIME 1u /* SYS_XMEM_ALLOC object           */
#define KOS_XMEM_TYPE_SEGMENT 2u /* loader-created EXE data segment */

struct kos_xmem_info_args {
	uint16_t handle;
	uint16_t buffer;
};

#if !defined(KOS_BOARD_MK2)
/* SYS_XMEM_MAP 25h {handle:u16, address:u16 out}
 *   -> HL = the map token (the latch value that opens the aperture onto
 *      this object) and `address` = the object's aperture address.
 * Only the caller's own mappable objects can be mapped: any other handle,
 * a non-mappable object or a bad block is KOS_EINVAL. */
struct kos_xmem_map_args {
	uint16_t handle;
	uint16_t address; /* out */
};
#endif

#if defined(KOS_BOARD_MK2)
#define KOS_SYSCALL_VIEW_PREPARE 0x2Eu
#define KOS_SYSCALL_VIEW_RELEASE 0x2Fu

/* SYS_VIEW_PREPARE 2Eh -> HL = the view id (H = 0, never 0).
 * The view shows object offset `offset_high << 16 | offset` in zone
 * `zone` (1-4): the zone's first page shows the object page holding that
 * offset and the following zone pages the object pages after it; a zone
 * page past the object's end keeps the program's own page.  `address`
 * is where the offset appears (the zone base + offset & 1FFFh) and `span`
 * how many bytes from there are valid: at most `length`, the end of the
 * zone and the end of the object.  Nothing is mapped yet.  A bad block, a
 * handle that is not one of the caller's live objects, a zone the
 * program did not declare, a CODE zone (it shows the loader's views of
 * the program's CODE segments), an offset outside the object (any
 * `offset_high` of 2 or more: past 128 KiB) or a zero length is
 * KOS_EINVAL; no free view (KOS_VIEW_MAX system-wide) is KOS_ENOSPC.
 * Nothing changes on an error. */
struct kos_view_prepare_args {
	uint16_t handle;      /* the caller's object */
	uint16_t offset;      /* object offset, bits 0-15 */
	uint8_t  offset_high; /* bits 16-23 */
	uint8_t  zone;        /* 1-4 */
	uint16_t length;      /* bytes wanted, >= 1 */
	uint16_t address;     /* out */
	uint16_t span;        /* out */
};

/* SYS_VIEW_RELEASE 2Fh {view:u8, reserved:u8} -> HL = 0.  A view id that
 * is not one of the caller's live views or a nonzero reserved byte is
 * KOS_EINVAL; an open view is KOS_EBUSY (close it first), and so is a
 * CODE segment's view, which stays until the program exits. */
struct kos_view_release_args {
	uint8_t view;
	uint8_t reserved;
};

/* The view operations of the `RST 28h` vector (docs/abi.md section 8.3):
 * H = the operation, L = the view id.  Returns carry clear and HL = 0, or
 * carry set, nothing changed and A = KOS_EBUSY (OPEN of an open view;
 * CLOSE of a view that is not its zone's last opened one) or KOS_EINVAL
 * (a dead, stale or foreign id, another H, CLOSE of a view that is not
 * open, or inside an event handler of a view opened outside it).  A
 * zone's views stack: CLOSE shows the view opened before it again, or
 * the program's own pages.  REPLACE (L = the view to show, E = the open
 * view it replaces) puts the first in the second's place on its zone's
 * stack in one operation: the zone shows the new view, the replaced one
 * is closed and the view below it is untouched.  The new view is checked
 * as OPEN checks it; E must be the last view opened in the new view's
 * zone (KOS_EBUSY otherwise, KOS_EINVAL when the zone shows none) and,
 * inside an event handler, one the handler opened (KOS_EINVAL).  A CODE
 * segment's view is always open: OPEN, CLOSE and REPLACE refuse it.
 *
 * ENTER (L = a CODE segment's view) runs the view as a new activation on
 * top of its CODE zone and returns HL = the activation's cookie
 * (80h | slot << 3 | generation, never a view id); LEAVE (L = a cookie)
 * ends the zone's last activation and shows the one below it, or the
 * zone's own pages.  Every ENTER is its own activation, also of a view
 * already on top.  ENTER refuses a dead, stale, foreign or DATA view
 * (KOS_EINVAL), any ENTER inside an event handler (KOS_EBUSY) and a full
 * activation pool (KOS_ENOSPC); LEAVE refuses a dead, stale or foreign
 * cookie or a view id (KOS_EINVAL), a cookie that is not its zone's last
 * activation and any LEAVE inside an event handler (KOS_EBUSY).
 *
 * Every other H, 0 included, is KOS_EINVAL.  Each operation writes
 * exactly its zone's entries.  Clobbers AF, BC, DE, HL; the caller's
 * interrupt state comes back. */
#define KOS_VIEW_OP_OPEN    0x01u
#define KOS_VIEW_OP_CLOSE   0x02u
#define KOS_VIEW_OP_ENTER   0x03u
#define KOS_VIEW_OP_LEAVE   0x04u
#define KOS_VIEW_OP_REPLACE 0x05u
#endif

/* SYS_PERSONALITY 0Fh {list:u16, count:u8, reserved:u8, entry:u16} - the
 * Mk2 board's one-way handoff to another machine personality (docs/abi.md
 * section 8.4); it does not return.  `list` addresses `count` page
 * records in the caller buffer window; record n names the object page
 * that becomes logical page n (n * 2000h) of the personality's 64 KiB space, so
 * `count` is KOS_PERSONALITY_PAGES.  Every record is checked before
 * anything changes: a bad block, a wrong count, a nonzero reserved byte,
 * a handle that is not one of the caller's live objects (freed, stale,
 * foreign), a page past the object's end, or an entry whose two bytes
 * below it hold the nucleus's switch code is KOS_EINVAL and KonaOS stays
 * intact.  Then the nucleus stops its interrupt and NMI sources, maps
 * the eight pages as the whole working mapping and jumps to `entry` with
 * interrupts masked and IM 1; leaving takes a reset.  No physical page
 * number crosses the ABI.  On the Mk1 board the number is unassigned
 * (KOS_ENOSYS). */
#define KOS_SYSCALL_PERSONALITY 0x0Fu
#define KOS_PERSONALITY_PAGES   8u

struct kos_personality_page {
	uint16_t handle;   /* the caller's object                  */
	uint8_t  page;     /* its 8 KiB page: object offset >> 13  */
	uint8_t  reserved; /* 0                                    */
};

struct kos_personality_args {
	uint16_t list;     /* count kos_personality_page records */
	uint8_t  count;    /* KOS_PERSONALITY_PAGES              */
	uint8_t  reserved; /* 0                                  */
	uint16_t entry;    /* the first instruction              */
};

#if defined(__SDCC)
_Static_assert(sizeof(struct kos_personality_page) == 4,
	       "personality page record must be 4 packed bytes");
_Static_assert(sizeof(struct kos_personality_args) == 6,
	       "personality block must be 6 packed bytes");
_Static_assert(__builtin_offsetof(struct kos_personality_args, entry) == 4,
	       "personality entry is the last word");
_Static_assert(sizeof(struct kos_xmem_alloc_args) == 4,
	       "xmem alloc block must be 4 packed bytes");
_Static_assert(sizeof(struct kos_xmem_free_args) == 2,
	       "xmem free block must be 2 packed bytes");
#if defined(KOS_BOARD_MK2)
_Static_assert(sizeof(struct kos_xmem_io_args) == 10,
	       "xmem io block must be 10 packed bytes");
_Static_assert(__builtin_offsetof(struct kos_xmem_io_args, offset_high) == 8,
	       "xmem io offset_high follows the length");
#else
_Static_assert(sizeof(struct kos_xmem_io_args) == 8,
	       "xmem io block must be 8 packed bytes");
#endif
_Static_assert(sizeof(struct kos_xmem_info) == 8,
	       "xmem info record must be 8 packed bytes");
_Static_assert(sizeof(struct kos_xmem_info_args) == 4,
	       "xmem info block must be 4 packed bytes");
_Static_assert(__builtin_offsetof(struct kos_xmem_io_args, offset) == 2,
	       "xmem io offset follows the handle");
_Static_assert(__builtin_offsetof(struct kos_xmem_io_args, buffer) == 4,
	       "xmem io buffer follows the offset");
_Static_assert(__builtin_offsetof(struct kos_xmem_io_args, length) == 6,
	       "xmem io length is the last word");
#if !defined(KOS_BOARD_MK2)
_Static_assert(sizeof(struct kos_xmem_map_args) == 4,
	       "xmem map block must be 4 packed bytes");
_Static_assert(__builtin_offsetof(struct kos_xmem_map_args, address) == 2,
	       "xmem map address is the second word");
#endif
#if defined(KOS_BOARD_MK2)
_Static_assert(sizeof(struct kos_view_prepare_args) == 12,
	       "view prepare block must be 12 packed bytes");
_Static_assert(__builtin_offsetof(struct kos_view_prepare_args, zone) == 5,
	       "view prepare zone follows offset_high");
_Static_assert(__builtin_offsetof(struct kos_view_prepare_args, span) == 10,
	       "view prepare span is the last word");
_Static_assert(sizeof(struct kos_view_release_args) == 2,
	       "view release block must be 2 packed bytes");
#endif
#endif

#endif /* KOS_XMEM_H */
