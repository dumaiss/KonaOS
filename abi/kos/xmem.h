/* KonaOS native extended-memory ABI (public native ABI).
 *
 * Process-owned objects occupy whole 8 KiB units and are reached by checked
 * copies or views in declared data zones. A byte-sized allocation is at most
 * 56 KiB; KOS_XMEM_FLAG_UNITS permits up to sixteen units (128 KiB).
 * Placement is private. Contents are undefined until the caller writes them.
 * Loader segment objects are released only at process exit.
 *
 * READ/WRITE use a 24-bit object offset and a ten-byte argument block.
 * Caller buffers follow the current mapping, including open views and CODE
 * activations, and may straddle zone edges. Every range and ownership check
 * completes before any byte moves. Argument blocks lie in 0100h-1FFFh;
 * buffers and info records lie in 0100h-DFFFh.
 *
 * SYS_VIEW_PREPARE/RELEASE manage views; RST 28h opens/closes/replaces them
 * or enters/leaves CODE activations. Syscall 25h is reserved (KOS_ENOSYS).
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

/* --- allocation flags --------------------------------------------------- */

/* Unknown flag bits are KOS_EINVAL. */
#define KOS_XMEM_FLAG_NONE     0x0000u
/* Count size, requested and allocated in 8 KiB units. */
#define KOS_XMEM_FLAG_UNITS    0x0002u

/* Allocation unit and byte-counted object limit. */
#define KOS_XMEM_SLOT_SIZE     0x2000u
#define KOS_XMEM_MAX_OBJECT    0xE000u
/* The largest object with `KOS_XMEM_FLAG_UNITS`: sixteen pages. */
#define KOS_XMEM_MAX_UNITS     16u

/* SYS_XMEM_ALLOC 20h {size:u16, flags:u16} -> HL = handle (>= 1).
 * A zero size or an unknown flag is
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
 *  offset_high:u8, reserved:u8} -> HL = bytes moved.
 * The transfer is between the object and the caller's buffer at `buffer`
 * (its bank follows the buffer-identity rule above).  The block is
 * 10 bytes and the object offset is `offset_high << 16 | offset`.  A bad
 * block or handle, a nonzero reserved byte, an offset/length outside the
 * object or a buffer outside the caller window is KOS_EINVAL, refused
 * before any byte moves; a copy-gate failure is KOS_EFAULT. */
struct kos_xmem_io_args {
	uint16_t handle;
	uint16_t offset;
	uint16_t buffer;
	uint16_t length;
	uint8_t  offset_high;
	uint8_t  reserved;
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
 * number crosses the ABI. */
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
_Static_assert(sizeof(struct kos_xmem_io_args) == 10,
	       "xmem io block must be 10 packed bytes");
_Static_assert(__builtin_offsetof(struct kos_xmem_io_args, offset_high) == 8,
	       "xmem io offset_high follows the length");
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
_Static_assert(sizeof(struct kos_view_prepare_args) == 12,
	       "view prepare block must be 12 packed bytes");
_Static_assert(__builtin_offsetof(struct kos_view_prepare_args, zone) == 5,
	       "view prepare zone follows offset_high");
_Static_assert(__builtin_offsetof(struct kos_view_prepare_args, span) == 10,
	       "view prepare span is the last word");
_Static_assert(sizeof(struct kos_view_release_args) == 2,
	       "view release block must be 2 packed bytes");
#endif

#endif /* KOS_XMEM_H */
