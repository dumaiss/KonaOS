/**
 * Every object, view and activation number resolves in the caller's table.
 * Equal numbers in different processes convey no access to each other.
 * Objects use (index << 4) | generation for 32 slots. Views use
 * (index << 3) | generation for 16 slots. The 16 activation cookies
 * additionally set bit 7. Generations run from 1 through 7.
 *
 * Object/view/personality ABI. Runtime objects own rounded8KiB physical
 * pages; requested logical size and allocated capacity differ.24-bit offsets
 * resolve object pages; buffer identity follows CURRENT caller DAT mapping,
 * including open DATA views/CODE activations. Prepared view metadata is
 * distinct from temporary OPEN/ENTER mapping activation; preparing alone
 * changes no map. Free refuses loader SEGMENT objects and OPEN referring
 * views, then invalidates closed descriptors before pages. Id generations
 * wrap. Personality validates eight object-page rows then performs one-way
 * takeover; controller release/reset requests are attempted with ignored
 * results, not confirmed universal quiesce. Publication names one whole page
 * for other processes to acquire under handles of their own. Packed requests
 * and register operations below define exact values.
 */

#ifndef KOS_XMEM_H
#define KOS_XMEM_H

#include "kos/types.h"
#include "kos/errno.h"

/**
 * RST30 selector for xmem alloc; syscall input/output blocks and
 * carry/primary-result rules are documented in this header. This is the current selector; it allocates no storage.
 */
#define KOS_SYSCALL_XMEM_ALLOC 0x20u
/**
 * RST30 selector for xmem free; syscall input/output blocks and
 * carry/primary-result rules are documented in this header. This is the current selector; it allocates no storage.
 */
#define KOS_SYSCALL_XMEM_FREE  0x21u
/**
 * RST30 selector for xmem read; syscall input/output blocks and
 * carry/primary-result rules are documented in this header. This is the current selector; it allocates no storage.
 */
#define KOS_SYSCALL_XMEM_READ  0x22u
/**
 * RST30 selector for xmem write; syscall input/output blocks and
 * carry/primary-result rules are documented in this header. This is the current selector; it allocates no storage.
 */
#define KOS_SYSCALL_XMEM_WRITE 0x23u
/**
 * RST30 selector for xmem info; syscall input/output blocks and
 * carry/primary-result rules are documented in this header. This is the current selector; it allocates no storage.
 */
#define KOS_SYSCALL_XMEM_INFO  0x24u
/**
 * RST30 selector for whole-page publication. HL addresses one
 * kos_xmem_name_args block and its operation selects publish, open or
 * withdraw. Carry set returns an errno in A, with every name, acquisition,
 * object and view unchanged.
 */
#define KOS_SYSCALL_XMEM_NAME  0x25u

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

/**
 * Four-byte size/flags request; bytes by default,8KiB units under UNITS.
 * Undefined-content rounded pages belong to returned runtime object; this
 * request owns no pages. SDCC layout is packed without inserted field
 * padding; multibyte fields are little-endian. Size/offset assertions pin layout where present. This record owns no allocation.
 */
struct kos_xmem_alloc_args {
	uint16_t size;
	uint16_t flags;
};

/**
 * Two-byte runtime-object release request. Invalid/stale/SEGMENT gives
 * EINVAL; any open referring view gives EBUSY before invalidation/free,
 * preserving ownership. Closed descriptors invalidate on success. SDCC
 * layout is packed without inserted field padding; multibyte fields are
 * little-endian. Size/offset assertions pin the layout where present. This
 * record owns no allocation.
 */
struct kos_xmem_free_args {
	uint16_t handle;
};

/**
 * Ten-byte object transfer block:
 * handle,low16offset,buffer,length,high8offset,reserved0. Offset is24bits and
 * bounds use allocated page capacity. length0 can use exact end and ignore
 * buffer; shared copy windows require serialization. SDCC layout is
 * packed without inserted field padding; multibyte fields are little-endian.
 * Size/offset assertions pin the layout where present. This record owns no
 * allocation.
 */
struct kos_xmem_io_args {
	uint16_t handle;
	uint16_t offset;
	uint16_t buffer;
	uint16_t length;
	uint8_t  offset_high;
	uint8_t  reserved;
};

/**
 * Eight-byte object snapshot: requested and rounded allocation in bytes or
 * UNITS,flags,type,reserved0. Caller owns copy; object handle/generation and
 * prepared mappings are separate state. SDCC layout is packed without
 * inserted field padding; multibyte fields are little-endian. Size/offset assertions pin layout where present. This record owns no allocation.
 */
struct kos_xmem_info {
	uint16_t requested; /* bytes asked for at allocation (UNITS: units) */
	uint16_t allocated; /* bytes reserved, whole slots (UNITS: units)   */
	uint16_t flags;     /* KOS_XMEM_FLAG_*               */
	uint8_t  type;      /* KOS_XMEM_TYPE_*               */
	uint8_t  reserved;
};

#define KOS_XMEM_TYPE_RUNTIME 1u /* SYS_XMEM_ALLOC object, published or not */
#define KOS_XMEM_TYPE_SEGMENT 2u /* loader-created EXE data segment */
#define KOS_XMEM_TYPE_SHARED  3u /* page acquired through XMEM_NAME OPEN */

/**
 * Four-byte handle/output-pointer INFO request borrowing writable
 * record. No object ownership transfer or mapping activation. SDCC
 * layout is packed without inserted field padding; multibyte fields are
 * little-endian. Size/offset assertions pin the layout where present. This
 * record owns no allocation.
 */
struct kos_xmem_info_args {
	uint16_t handle;
	uint16_t buffer;
};

/* XMEM_NAME operations. All three refuse with KOS_EBUSY inside an event
 * handler. Any other operation is KOS_EINVAL.
 *
 * PUBLISH names the caller's object `source` and returns 0. The object must
 * be a runtime object of exactly 8192 bytes allocated without
 * KOS_XMEM_FLAG_UNITS (KOS_EINVAL). The caller initializes all 8192 bytes
 * first, because every byte becomes visible to every process that opens the
 * name. KOS_EEXIST: the name is in use. KOS_EBUSY: the object already has a
 * publication, or a withdrawn one still has acquisitions. KOS_ENOSPC: all
 * 16 publication slots are in use. The source retains its local row.
 *
 * OPEN acquires the named page and returns a positive handle of type
 * KOS_XMEM_TYPE_SHARED. The handle is process-local. Repeated OPEN
 * returns the same live handle until its last acquisition is released.
 * KOS_ENOSPC after 255 acquisitions or if the first OPEN cannot obtain
 * a local object slot and storage. Each successful OPEN requires one
 * successful XMEM_FREE. A refusal, including KOS_EBUSY, retains ownership.
 * Discard the handle after final release. The holder can read and write the page. There is
 * no permission or concurrency control. KOS_ENOENT: no such name.
 *
 * WITHDRAW removes the name from `source` and returns 0. KOS_ENOENT: no
 * such name. KOS_EINVAL: the name belongs to another object.
 *
 * Freeing the source and the publisher's exit also remove the name.
 * Acquisitions survive all three until their own processes release them or
 * exit. Contents after a publisher that fails during an update are
 * unspecified. Names and handles can be reused. */
#define KOS_XMEM_NAME_PUBLISH  1u
#define KOS_XMEM_NAME_OPEN     2u
#define KOS_XMEM_NAME_WITHDRAW 3u

/**
 * Six-byte publication request, packed and little-endian, wholly in
 * 0100h-1FFFh. `name` borrows a NUL-terminated string of one to eight ASCII
 * letters, digits, underscores or dots below E000h in the caller's current
 * map. Letters compare without case. The kernel reads at most nine bytes and
 * refuses a longer name with KOS_EINVAL. This record owns no storage.
 */
struct kos_xmem_name_args {
	uint8_t  op;       /* KOS_XMEM_NAME_*                           */
	uint8_t  reserved; /* 0                                         */
	uint16_t name;     /* address of the string                     */
	uint16_t source;   /* PUBLISH, WITHDRAW: caller's object; OPEN: 0 */
};

/**
 * RST30 selector for view prepare; syscall input/output blocks and
 * carry/primary-result rules are documented in this header. This is the current selector; it allocates no storage.
 */
#define KOS_SYSCALL_VIEW_PREPARE 0x2Eu
/**
 * RST30 selector for view release; syscall input/output blocks and
 * carry/primary-result rules are documented in this header. This is the current selector; it allocates no storage.
 */
#define KOS_SYSCALL_VIEW_RELEASE 0x2Fu

/**
 * Twelve-byte DATA-view request: owned object,24-bit offset,declared DATA
 * zone,positive length and output address/span. Success owns descriptor
 * metadata but does not map it; span clamps request to zone/object capacity.
 * Object free invalidates closed views; OPEN prevents free. SDCC layout
 * is packed without inserted field padding; multibyte fields are
 * little-endian. Size/offset assertions pin the layout where present. This
 * record owns no allocation.
 */
struct kos_view_prepare_args {
	uint16_t handle;      /* the caller's object */
	uint16_t offset;      /* object offset, bits 0-15 */
	uint8_t  offset_high; /* bits 16-23 */
	uint8_t  zone;        /* 1-4 */
	uint16_t length;      /* bytes wanted, >= 1 */
	uint16_t address;     /* out */
	uint16_t span;        /* out */
};

/**
 * Two-byte prepared-view release request {view,reserved0}. Open DATA or pinned
 * CODE descriptor returns EBUSY, invalid ownership/id EINVAL. Success frees
 * metadata only, not object pages. SDCC layout is packed without
 * inserted field padding; multibyte fields are little-endian. Size/offset assertions pin layout where present. This record owns no allocation.
 */
struct kos_view_release_args {
	uint8_t view;
	uint8_t reserved;
};

/* The view operations of the `RST 28h` vector (docs/abi.md section 8.3):
 * H = the operation, L = the view id.  Returns carry clear and HL = 0, or
 * carry set, nothing changed and A = KOS_EBUSY (OPEN of an open view;
 * CLOSE of a view that is not its zone's last opened one) or KOS_EINVAL
 * (a dead or stale local id, another H, CLOSE of a view that is not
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
 * already on top.  ENTER refuses a dead, stale or DATA view
 * (KOS_EINVAL), any ENTER inside an event handler (KOS_EBUSY) and a full
 * activation pool (KOS_ENOSPC); LEAVE refuses a dead or stale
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

/**
 * RST30 selector for personality; syscall input/output blocks and
 * carry/primary-result rules are documented in this header. This is the current selector; it allocates no storage.
 */
#define KOS_SYSCALL_PERSONALITY 0x0Fu
#define KOS_PERSONALITY_PAGES   8u

/* Operations. ENTER is the takeover. RESOLVE changes nothing: it stores the
 * physical page of each of the eight records in the 8 bytes at `entry`, and
 * returns the first page of the running KonaOS image, 0 when no boot loader
 * started it. The numbers are for code that owns the machine after a
 * takeover and has to find pages outside its map (docs/personalities.md). */
#define KOS_PERSONALITY_ENTER   0u
#define KOS_PERSONALITY_RESOLVE 1u

/**
 * Four-byte borrowed takeover page selector {owned object,page
 * index,reserved0}. Eight rows provide complete logical0..7 map. Caller holds list/object lifetime through validated
 * one-way handoff. SDCC layout is packed without inserted field
 * padding; multibyte fields are little-endian. Size/offset assertions pin layout where present. This record owns no allocation.
 */
struct kos_personality_page {
	uint16_t handle;   /* the caller's object                  */
	uint8_t  page;     /* its 8 KiB page: object offset >> 13  */
	uint8_t  reserved; /* 0                                    */
};

/**
 * Six-byte low-window takeover request pointing to eight page
 * records,count8,operation,entry. Accepted transition abandons KonaOS with no
 * return/rollback; controller stop requests are attempted without
 * acknowledgement guarantee. SDCC layout is packed without inserted
 * field padding; multibyte fields are little-endian. Size/offset assertions pin layout where present. This record owns no allocation.
 */
struct kos_personality_args {
	uint16_t list;     /* count kos_personality_page records */
	uint8_t  count;    /* KOS_PERSONALITY_PAGES              */
	uint8_t  operation; /* KOS_PERSONALITY_ENTER or _RESOLVE  */
	uint16_t entry;    /* the first instruction, or a buffer */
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
_Static_assert(sizeof(struct kos_xmem_name_args) == 6,
	       "xmem name block must be 6 packed bytes");
_Static_assert(__builtin_offsetof(struct kos_xmem_name_args, name) == 2,
	       "xmem name address follows the reserved byte");
_Static_assert(__builtin_offsetof(struct kos_xmem_name_args, source) == 4,
	       "xmem name source is the last word");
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
