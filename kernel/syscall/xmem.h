/*
 * KonaOS extended-memory syscall drivers (kernel-private interface).
 *
 * The stable numbers and packed argument blocks are the public ABI
 * (abi/kos/xmem.h, abi/kos/seg.h); this header is the private seam between
 * the syscall dispatcher (kernel/syscall.c), the driver bodies
 * (kernel/syscall/xmem.c) and the process teardown that releases a pid's
 * objects (kernel/process/process.c).
 */

#ifndef KONAOS_KERNEL_SYSCALL_XMEM_H
#define KONAOS_KERNEL_SYSCALL_XMEM_H

#include "kos/types.h"
#include "kos/xmem.h"
#include "kernel/memory/view_layout.h"

#define XMEM_MAX_OBJECTS 32u
#define XMEM_MAX_PAGES KOS_XMEM_MAX_UNITS

/** Body of KOS_SYSCALL_XMEM_NAME: validate the low block and its borrowed
 * string, then publish, acquire or withdraw inside the serialized manager.
 * Results use normal syscall success/error storage. */
void kos_shm_named(uint16_t block);

/* The boot initializer and the serialized manager use the same row. */
struct xmem_object {
	uint8_t used;
	uint8_t pid;
	uint8_t gen;
	uint8_t count;
	uint8_t flags;
	uint8_t type;
	uint16_t requested;
	uint8_t pages[XMEM_MAX_PAGES];
	uint8_t seg;
	uint8_t zone;
};

/** Serialized object rows in manager DATA, including the system slot range. */
extern struct xmem_object xmem_table[SR_OBJECT_MAX];

/** Borrow the fixed prepared descriptors from serialized management CODE. */
struct kos_view *kos_system_views(void);

enum {
	KOS_XMEM_SYSTEM_REPLACE = 1,
	KOS_XMEM_SYSTEM_READ,
	KOS_XMEM_SYSTEM_PREPARE,
	KOS_XMEM_SYSTEM_RELEASE,
	KOS_XMEM_SYSTEM_FREE,
	KOS_XMEM_MANAGER_DISPATCH,
	KOS_XMEM_MANAGER_PROCESS_RELEASE,
	KOS_XMEM_MANAGER_SEGMENT_ALLOC,
	KOS_XMEM_MANAGER_CODE_VIEW,
	KOS_XMEM_MANAGER_PERSONALITY_MAP,
	KOS_XMEM_MANAGER_HANDLER_CLOSE,
};

/* Stable-stack request. Dispatch uses view as the public syscall number and
 * offset as the caller block. Process release uses view as the pid.
 * All borrowed buffers and lists survive DAT5–6
 * displacement. REPLACE copies the preserved prefix, then overlays inline
 * metadata and an optional span of immutable ROM pages. */
struct kos_xmem_system_request {
	uint8_t op;
	uint8_t view;
	volatile uint16_t *owner;
	uint16_t expected;
	uint16_t size;
	uint16_t preserve;
	const uint8_t *source;
	uint8_t source_count;
	uint16_t source_offset;
	uint16_t append_offset;
	uint16_t append;
	const uint8_t *header;
	uint16_t header_length;
	uint8_t *buffer;
	uint16_t offset;
	uint16_t length;
};

#if defined(__SDCC)
_Static_assert(sizeof(struct kos_xmem_system_request) == SR_REQUEST_SIZE,
	       "manager gate checks the entire packed request");
#endif

/**
 * Invoke serialized system object management through the fixed gate.
 * Requires system bank and an admitted foreground stack. The request
 * resides in nucleus entries 1–2 or common. Borrowed system-replacement
 * buffers, page lists and the optional owner word reside in entries 1–2.
 * Restores CODE and DATA6 predecessors with SP and IFF unchanged. Returns
 * zero or a negative KonaOS error. No IRQ caller.
 */
int kos_xmem_system_invoke(struct kos_xmem_system_request *request);

/**
 * Apply a system object operation while manager CODE and metadata are mapped.
 * Only the fixed admission gate calls this entry. All pointers are borrowed
 * for the operation. XMEM rows, prepared views and the allocator are serialized.
 */
int kos_xmem_system_manage(struct kos_xmem_system_request *request);

/**
 * Route view prepare/release and XMEM/segment-info requests to validating
 * bodies. An unassigned number publishes ENOSYS. No local mapping or allocation; each selected body owns
 * result state.
 */
void kos_xmem_dispatch(uint8_t number, uint16_t block);

/*
 * Create a loader-owned segment object for the selected process. The
 * page-list contract and failure codes are specified below.
 */
/**
 * Loader-only segment allocation for supported pid/id/kind/zone/nonzero size.
 * Return zero, -EINVAL or -ENOSPC with nothing held on failure; on success
 * copy allocated page ids into writable pages (at least eight bytes,
 * common or stack storage across a CODE crossing). Store SEGMENT metadata; no
 * duplicate-id or full zone-fit validation here, because loader validates
 * rows. Segment pages live until process teardown.
 */
int kos_xmem_segment_alloc(uint8_t pid, uint8_t id, uint8_t kind,
			   uint8_t zone, uint16_t size, uint8_t *pages);

/**
 * Resolve owned CODE segment, validate declared CODE zone/width and obtain
 * free view. Build zone-width pages from segment followed by home backing;
 * publish pinned OPEN|CODE generation and return view id. Return
 * -EINVAL/-ENOSPC before publication on refusal. This is a persistent
 * descriptor pin, not an active CODE invocation or immediate DAT remap.
 */
int kos_xmem_code_view(uint8_t pid, uint8_t id);

/**
 * Return physical SRAM page for live owned handle and in-range object page;
 * otherwise zero sentinel. Borrowed value remains valid only while object
 * survives. Used to validate personality list before abandoning object
 * ownership; no DAT write.
 */
uint8_t kos_xmem_page(uint16_t handle, uint8_t page, uint8_t pid);

/**
 * Validate eight page records and resolve caller-owned SRAM pages before
 * irreversible takeover. Invalid block/list/count/reserved/handle/page or
 * entry push overlap with fixed switch returns EINVAL. After DI, reset RT
 * routing, attempt IOC RT release and sound reset without checking IPC
 * statuses, stop all CTC channels and call fixed switch. Accepted handoff
 * abandons process/object/driver state in place and never returns; no
 * rollback or returning-personality bridge exists.
 */
void kos_personality_enter(uint16_t block);

/**
 * Drop every live object owned by pid, leaving other pids untouched. Teardown
 * must first invalidate that pid views/activations and arrange that its
 * mapping is abandoned. No live-map restoration or provider/device close is
 * performed. A negative result requires terminal containment before PID sweep.
 */
int kos_xmem_release_process(uint8_t pid);

#endif /* KONAOS_KERNEL_SYSCALL_XMEM_H */
