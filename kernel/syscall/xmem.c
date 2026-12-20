/*
 * KonaOS extended-memory, segment and view syscalls.
 *
 * Objects are process-owned lists of 8 KiB pages or counted whole-page
 * aliases. Allocation counts bytes or KOS_XMEM_FLAG_UNITS. I/O uses
 * 24-bit offsets and copies directly
 * between object pages and the caller's current mapping, including zones.
 * Contents are undefined until written. Handles encode a table index and
 * generation and reject stale or foreign owners before changing state.
 * Loader segments retain their id, kind and zone; each CODE segment has
 * a pinned view. DATA views are prepared against a declared zone and
 * opened/closed through RST 28h. Unassigned operation 27h returns ENOSYS.
 */


#include "kos/syscall.h"
#include "kos/xmem.h"
#include "kos/seg.h"
#include "kos/errno.h"
#include "process.h"
#include "exe.h"
#include "kernel/memory/pages.h"
#include "kernel/memory/view.h"

#include "diag.h"
#include "xmem.h"

/*
 * Pool bounds and handle encoding are private to serialized object state.
 * Generation zero is invalid; handle >> 4 selects one of 32 rows (bits 4..8).
 * Page count is capacity, not requested-byte initialization.
 */
/* Generations 1..7: the object handle is (index << 4) | generation. */
#define XMEM_GENERATIONS 8u
#define XMEM_IO_OFFSET_HIGH_LIMIT 4u
#define XMEM_HANDLE_MAX  ((uint16_t)(XMEM_MAX_OBJECTS * 16u - 1u))

/* A loader segment's `seg`: its EXE kind and container id. */
#define XMEM_SEG(kind, id) ((uint8_t)(((kind) << 4) | (id)))
#define XMEM_SEG_KIND(seg) ((uint8_t)((seg) >> 4))
#define XMEM_SEG_ID(seg)   ((uint8_t)((seg) & 0x0Fu))

/**
 * Serialized object metadata. Application rows are keyed by PID, system rows
 * by slot membership. The allocator owns the backing pages.
 */
struct xmem_object xmem_table[SR_OBJECT_MAX];
_Static_assert(KOS_PAGE_OWNER_NUCLEUS == SR_ALLOCATOR_TAG &&
	       SR_LIFECYCLE_TAG_LAST < SR_ALLOCATOR_TAG,
	       "system backing must use a separate allocator tag");
_Static_assert(PROCESS_TABLE_SIZE <= SR_OWNER,
	       "native system view identity is outside application PIDs");
_Static_assert(XMEM_MAX_OBJECTS == SR_APPLICATION_OBJECTS &&
	       KOS_VIEW_MAX == SR_APPLICATION_VIEWS &&
	       KOS_ACT_MAX == SR_APPLICATION_ACTIVATIONS &&
	       KOS_ZONES_MAX == SR_APPLICATION_ZONES, "unchanged application pools");

#if defined(__SDCC)
_Static_assert(sizeof(struct xmem_object) == SR_OBJECT_SIZE,
	       "xmem object entry must be 26 packed bytes");
_Static_assert(XMEM_MAX_PAGES == 16u,
	       "an object is at most sixteen pages");
_Static_assert((((XMEM_IO_OFFSET_HIGH_LIMIT - 1u) << 3) |
	       (0xFFFFu >> KOS_DAT_PAGE_SHIFT)) <= 31u,
	       "an admitted transfer page index is at most thirty-one");
_Static_assert((KOS_XMEM_MAX_OBJECT >> KOS_DAT_PAGE_SHIFT) == 7u,
	       "a byte-sized object is at most seven pages");
_Static_assert(EXE_MAX_SEGMENTS <= 15u && EXE_SEG_KIND_CODE <= 15u &&
	       EXE_SEG_KIND_DATA <= 15u,
	       "a segment's kind and id fit its seg byte");
_Static_assert((EXE_SEG_MAX_BYTES >> KOS_DAT_PAGE_SHIFT) + 1u <=
	       KOS_DAT_ENTRIES,
	       "a segment's pages fit the loader's eight-byte page list");
_Static_assert(EXE_SEG_KIND_CODE == KOS_SEG_KIND_CODE &&
	       EXE_SEG_KIND_DATA == KOS_SEG_KIND_DATA,
	       "segment kinds must match the ABI");
_Static_assert(KOS_VIEW_PAGES == 6u && KOS_ZONES_MAX == EXE_ZONES_MAX,
	       "a view shows at most a whole zone");
#endif

/**
 * Resolve liveness after pool bounds have been checked. Generations wrap
 * 1..7. Borrowed rows remain valid while their management data is mapped.
 */
static struct xmem_object *xmem_lookup_live(uint16_t handle)
{
	struct xmem_object *obj = &xmem_table[(uint8_t)(handle >> 4)];

	if (obj->used == 0u || (uint8_t)(handle & 0x0Fu) != obj->gen) {
		return (struct xmem_object *)0;
	}
	return obj;
}

/* A live slot links two application rows by compact index:5/gen:3.
 * Zero links are absent. A withdrawn alias remains allocated until every
 * PID count drains. The key has no lifetime interest of its own. */
#define SHM_ALIAS KOS_XMEM_TYPE_SHARED
#define SHM_BOUND 2u
#define SHM_PID 0x80u
#define SHM_LINK(i, g) ((uint8_t)(((i) << 3) | (g)))
#define SHM_TAG(i) ((uint8_t)(SR_LIFECYCLE_TAG_FIRST + (i)))
struct shm_entry {
	uint8_t key[8], refs[PROCESS_TABLE_SIZE];
	uint8_t alias, source, page;
};
struct shm_entry shm_names[SR_SHM_SLOTS];

_Static_assert(sizeof(struct shm_entry) == SR_SHM_STRIDE &&
	       __builtin_offsetof(struct shm_entry, refs) == 8u &&
	       __builtin_offsetof(struct shm_entry, alias) == 15u &&
	       __builtin_offsetof(struct shm_entry, source) == 16u &&
	       __builtin_offsetof(struct shm_entry, page) == 17u &&
	       SR_SHM_SLOTS == 8u && PROCESS_TABLE_SIZE == 7u &&
	       SHM_TAG(XMEM_MAX_OBJECTS - 1u) == SR_LIFECYCLE_TAG_LAST,
	       "registry clear length, compact links and allocator tag range");

/** Only the matching live alias and an actual local count authorize use. */
static uint8_t shm_member(struct xmem_object *o, uint8_t index, uint8_t pid)
{
	uint8_t slot = (uint8_t)(o->pid - SHM_PID);
	struct shm_entry *s;

	if (o->type != SHM_ALIAS || slot >= SR_SHM_SLOTS || pid >= PROCESS_TABLE_SIZE) {
		return 0u;
	}
	s = &shm_names[slot];
	return s->alias == SHM_LINK(index, o->gen) && s->refs[pid] != 0u;
}

/**
 * Resolve the complete application handle before inspecting local ownership.
 * Fast-paths private handles (`obj->pid == pid`) in registers without frame
 * setup, delegating only foreign or shared-alias handles to `shm_member`.
 */
static struct xmem_object *xmem_lookup(uint16_t handle, uint8_t pid) __naked
{
	(void)handle;
	(void)pid;
	(void)shm_member;
	__asm
	; Routine: xmem_lookup
	; Entry: HL=16-bit handle, stacked byte=pid (sdcccall 1).
	;        Manager CODE and DATA visible.
	; Exit: DE=&xmem_table[index] or 0. Pops stacked pid byte.
	; Clobbers: AF/BC/DE/HL. IX, IY, alternates, IFF and mapping unchanged.
	; Stack: consumes 1-byte argument; 0 extra bytes on private fast path,
	;        4 extra bytes plus shm_member on alias slow path; no IRQ callers.
	; Phase 1: pop stacked pid into B and reject handle == 0 or > 0x01FF.
	pop	de
	dec	sp
	pop	af
	push	de
	ld	b,a
	ld	a,h
	cp	#2
	jr	nc,00161$
	or	l
	jr	z,00161$
	; Phase 2: extract gen (C) and index 0..31 (E), compute HL=&xmem_table[index].
	ld	a,l
	and	#0x0f
	ld	c,a
	srl	h
	ld	a,l
	rra
	rrca
	rrca
	rrca
	and	#0x1f
	ld	e,a
	ld	d,#0
	ld	l,a
	ld	h,d
	add	hl,hl
	add	hl,de
	add	hl,hl
	add	hl,hl
	add	hl,de
	add	hl,hl
	ld	a,l
	add	a,#<_xmem_table
	ld	l,a
	ld	a,h
	adc	a,#>_xmem_table
	ld	h,a
	; Phase 3: verify liveness, generation and private ownership before falling
	; back to shm_member(obj, index, pid).
	ld	a,(hl)
	or	a
	jr	z,00161$
	inc	hl
	inc	hl
	ld	a,(hl)
	cp	c
	jr	nz,00161$
	dec	hl
	ld	a,(hl)
	dec	hl
	cp	b
	jr	nz,00162$
	ex	de,hl
	ret
00162$:
	push	hl
	ld	c,e
	push	bc
	call	_shm_member
	pop	de
	or	a
	ret	nz
00161$:
	ld	de,#0x0000
	ret
	__endasm;
}

/**
 * Resolve a live system-pool handle by slot range and generation.
 * Membership is independent of the physical allocator tag and row pid.
 */
static struct xmem_object *system_lookup(uint16_t handle)
{
	struct xmem_object *obj;
	uint8_t i;

	if (handle <= XMEM_HANDLE_MAX || handle >= SR_OBJECT_MAX * 16u) {
		return (struct xmem_object *)0;
	}
	obj = xmem_lookup_live(handle);
	if (obj == (struct xmem_object *)0 || obj->pid != 0u ||
	    (obj->type != KOS_XMEM_TYPE_RUNTIME && obj->type != KOS_XMEM_TYPE_SEGMENT) ||
	    obj->count == 0u || obj->count > XMEM_MAX_PAGES ||
	    obj->requested == 0u ||
	    (obj->count < 8u && obj->requested > ((uint16_t)obj->count << KOS_DAT_PAGE_SHIFT))) {
		return (struct xmem_object *)0;
	}
	for (i = 0u; i < obj->count; ++i) {
		uint8_t page = (uint8_t)(obj->pages[i] - KOS_DAT_SRAM_FIRST);
		if (page >= KOS_DAT_SRAM_PAGES || kos_page_owner[page] != KOS_PAGE_OWNER_NUCLEUS) {
			return (struct xmem_object *)0;
		}
	}
	return obj;
}

/**
 * Return first unused object-table index in the supplied pool, or FFh. Does
 * not reserve it; caller serializes lookup and publication.
 */
static uint8_t xmem_free_index(uint8_t index, uint8_t end)
{
	for (; index < end; ++index) {
		if (xmem_table[index].used == 0u) {
			return index;
		}
	}
	return 0xFFu;
}

/**
 * For free index and supported pid, allocate count pages all-or-none, then
 * advance generation 1..7 and publish used/owner/count/requested with seg=0.
 * Return zero or -ENOSPC; caller sets flags/type/zone before exposure and
 * contents remain undefined. Table/pages share object lifetime; no mapping is
 * opened.
 */
static int xmem_take(uint8_t index, uint8_t pid, uint8_t count,
		     uint16_t requested)
{
	struct xmem_object *obj = &xmem_table[index];

	if (kos_pages_alloc(pid, count, obj->pages) != 0) {
		return -KOS_ENOSPC;
	}
	obj->gen = (uint8_t)(obj->gen + 1u);
	if (obj->gen >= XMEM_GENERATIONS) {
		obj->gen = 1u;
	}
	obj->pid = index < XMEM_MAX_OBJECTS ? pid : 0u;
	obj->count = count;
	obj->requested = requested;
	obj->seg = 0u;
	obj->used = 1u;
	return 0;
}

/**
 * Release live object index pages then mark unused, preserving generation for
 * reuse. Caller first invalidates its prepared views and ensures no live
 * mapping refers to pages. No owner/index validation or view cleanup is
 * performed here.
 */
static void xmem_drop(uint8_t index)
{
	struct xmem_object *obj = &xmem_table[index];

	uint8_t allocator_pid = index < XMEM_MAX_OBJECTS ? obj->pid : KOS_PAGE_PID_NUCLEUS;
	kos_pages_free(allocator_pid, obj->pages, obj->count);
	obj->used = 0u;
}

/**
 * Validate caller block/pid, nonzero size and units-only flags, then find
 * table row and allocate rounded pages or requested units. Publish owned
 * generation handle; EINVAL covers invalid arguments and ENOSPC covers
 * capacity, oversized request or row exhaustion. Contents are undefined and
 * allocation creates no view/mapping.
 *
 * Implementation walkthrough:
 * 1. Validate pid/block/size/flags before allocator state can change.
 * 2. Derive page count and size limit using requested byte or page-unit
 * interpretation.
 * 3. Reserve pages all-or-none and publish object metadata/handle; no mapping or
 * initialization.
 */
void kos_xmem_alloc(uint16_t block)
{
	struct kos_xmem_alloc_args *args = (struct kos_xmem_alloc_args *)block;
	struct xmem_object *obj;
	uint8_t pid = process_current_pid();
	uint8_t index;
	uint16_t size;
	uint16_t flags;
	uint16_t limit;
	uint8_t count;

	/* Phase 1: Validate pid/block/size/flags before allocator state can change. */
	if (!kos_syscall_block_ok(block, sizeof(*args)) ||
	    pid >= PROCESS_TABLE_SIZE) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	size = args->size;
	flags = args->flags;
	if (size == 0u ||
	    (flags & (uint16_t)~(uint16_t)KOS_XMEM_FLAG_UNITS) != 0u) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	/* Phase 2: Derive page count and size limit using requested byte or page-unit
	 * interpretation.
	 */
	if ((flags & KOS_XMEM_FLAG_UNITS) != 0u) {
		limit = KOS_XMEM_MAX_UNITS;
		count = (uint8_t)size;
	} else {
		limit = KOS_XMEM_MAX_OBJECT;
		count = (uint8_t)((size >> KOS_DAT_PAGE_SHIFT) +
				  ((size & (KOS_DAT_PAGE_SIZE - 1u)) != 0u));
	}
	/* Phase 3: Reserve pages all-or-none and publish object metadata/handle; no
	 * mapping or initialization.
	 */
	index = xmem_free_index(0u, XMEM_MAX_OBJECTS);
	if (size > limit || index == 0xFFu ||
	    xmem_take(index, pid, count, size) != 0) {
		kos_syscall_error(KOS_ENOSPC);
		return;
	}
	obj = &xmem_table[index];
	obj->flags = (uint8_t)flags;
	obj->type = KOS_XMEM_TYPE_RUNTIME;
	obj->zone = 0u;
	kos_syscall_success((uint16_t)(((uint16_t)index << 4) | obj->gen));
}

/**
 * Loader-only segment allocation for supported pid/id/kind/zone/nonzero size.
 * Return zero, -EINVAL or -ENOSPC with nothing held on failure; on success
 * copy allocated page ids into writable pages (at least eight bytes,
 * common or stack storage across a CODE crossing). Store SEGMENT metadata; no
 * duplicate-id or full zone-fit validation here, because loader validates
 * rows. Segment pages live until process teardown.
 *
 * Implementation walkthrough:
 * 1. Validate loader metadata before selecting object slot.
 * 2. Allocate rounded segment pages; refusal holds no object.
 * 3. Publish segment metadata and copy page ids to stable caller stack output.
 */
int kos_xmem_segment_alloc(uint8_t pid, uint8_t id, uint8_t kind,
			   uint8_t zone, uint16_t size, uint8_t *pages)
{
	struct xmem_object *obj;
	uint8_t index;
	uint8_t i;

	/* Phase 1: Validate loader metadata before selecting object slot. */
	if (pid >= PROCESS_TABLE_SIZE || id == 0u || id > EXE_MAX_SEGMENTS ||
	    size == 0u || zone > KOS_ZONES_MAX ||
	    (kind != EXE_SEG_KIND_DATA &&
	     (kind != EXE_SEG_KIND_CODE || zone == 0u))) {
		return -KOS_EINVAL;
	}
	/* Phase 2: Allocate rounded segment pages; refusal holds no object. */
	index = xmem_free_index(0u, XMEM_MAX_OBJECTS);
	if (index == 0xFFu ||
	    xmem_take(index, pid,
		      (uint8_t)((size >> KOS_DAT_PAGE_SHIFT) +
				((size & (KOS_DAT_PAGE_SIZE - 1u)) != 0u)),
		      size) != 0) {
		return -KOS_ENOSPC;
	}
	/* Phase 3: Publish segment metadata and copy page ids to stable caller stack
	 * output.
	 */
	obj = &xmem_table[index];
	obj->flags = KOS_XMEM_FLAG_NONE;
	obj->type = KOS_XMEM_TYPE_SEGMENT;
	obj->seg = XMEM_SEG(kind, id);
	obj->zone = zone;
	for (i = 0u; i < obj->count; ++i) {
		pages[i] = obj->pages[i];
	}
	return 0;
}

/**
 * Find first live segment with matching pid/id and write its table index to
 * nonnull index on success. Return borrowed manager row or NULL without touching
 * index. Caller validates pid before indexing process state later.
 */
static struct xmem_object *xmem_segment_find(uint8_t pid, uint8_t id,
					     uint8_t *index)
{
	uint8_t i;

	for (i = 0u; i < XMEM_MAX_OBJECTS; ++i) {
		struct xmem_object *obj = &xmem_table[i];

		if (obj->used != 0u && obj->pid == pid && obj->seg != 0u &&
		    XMEM_SEG_ID(obj->seg) == id) {
			*index = i;
			return obj;
		}
	}
	return (struct xmem_object *)0;
}

/**
 * Return first view whose low live generation is zero, or KOS_VIEW_MAX. No
 * reservation or mapping occurs; serialized caller owns publication.
 */
static uint8_t xmem_view_free(struct kos_view *views, uint8_t index, uint8_t end)
{
	for (; index < end; ++index) {
		if ((views[index].gen & KOS_VIEW_GEN_MASK) == 0u) {
			break;
		}
	}
	return index;
}

/**
 * Compute next 1..7 generation from free view saved-last bits. Wrap is
 * intentional and not perpetual uniqueness; index is caller-validated.
 */
static uint8_t xmem_view_gen(const struct kos_view *view)
{
	uint8_t gen = (uint8_t)(((view->gen >> KOS_VIEW_LAST_SHIFT) &
				 KOS_VIEW_GEN_MASK) + 1u);

	return (gen > KOS_VIEW_GEN_MASK) ? 1u : gen;
}

static void xmem_view_publish(struct kos_view *view, uint8_t pid, uint8_t zone,
			      uint8_t object, uint8_t entry, uint8_t count,
			      uint8_t gen)
{
	view->pid = pid;
	view->zone = zone;
	view->below = 0u;
	view->object = object;
	view->entry = entry;
	view->count = count;
	view->gen = gen;
}

static void xmem_view_invalidate(struct kos_view *view)
{
	view->gen = (uint8_t)((view->gen & KOS_VIEW_GEN_MASK) << KOS_VIEW_LAST_SHIFT);
}

/**
 * Resolve owned CODE segment, validate declared CODE zone/width and obtain
 * free view. Build zone-width pages from segment followed by home backing;
 * publish pinned OPEN|CODE generation and return view id. Return
 * -EINVAL/-ENOSPC before publication on refusal. This is a persistent
 * descriptor pin, not an active CODE invocation or immediate DAT remap.
 *
 * Implementation walkthrough:
 * 1. Resolve owned CODE segment and validate bound zone before selecting a free
 * view.
 * 2. Refuse table exhaustion before any live descriptor publication.
 * 3. Fill full-zone backing, then publish pinned OPEN|CODE descriptor and
 * generation
 * id.
 */
int kos_xmem_code_view(uint8_t pid, uint8_t id)
{
	struct xmem_object *obj;
	struct kos_view *view;
	const uint8_t *own;
	uint8_t object = 0u;
	uint8_t plan;
	uint8_t first;
	uint8_t width;
	uint8_t index;
	uint8_t gen;
	uint8_t i;

	/* Phase 1: Resolve owned CODE segment and validate bound zone before selecting a
	 * free view.
	 */
	obj = (pid < PROCESS_TABLE_SIZE)
		? xmem_segment_find(pid, id, &object)
		: (struct xmem_object *)0;
	if (obj == (struct xmem_object *)0 ||
	    XMEM_SEG_KIND(obj->seg) != EXE_SEG_KIND_CODE ||
	    obj->zone == 0u || obj->zone > KOS_ZONES_MAX) {
		return -KOS_EINVAL;
	}
	plan = kos_zone_state[pid].plan[obj->zone - 1u];
	first = EXE_ZONE_FIRST(plan);
	width = EXE_ZONE_COUNT(plan);
	if (EXE_ZONE_USE(plan) != EXE_ZONE_USE_CODE || obj->count > width) {
		return -KOS_EINVAL;
	}
	/* Phase 2: Refuse table exhaustion before any live descriptor publication. */
	index = xmem_view_free(kos_views, 0u, KOS_VIEW_MAX);
	if (index == KOS_VIEW_MAX) {
		return -KOS_ENOSPC;
	}
	/* Phase 3: Fill full-zone backing, then publish pinned OPEN|CODE descriptor and
	 * generation id.
	 */
	view = &kos_views[index];
	own = &kos_dat_images[pid][first];
	for (i = 0u; i < width; ++i) {
		view->pages[i] = (i < obj->count) ? obj->pages[i] : own[i];
	}
	gen = xmem_view_gen(view);
	xmem_view_publish(view, pid, obj->zone, object,
			  (uint8_t)(KOS_DAT_ENTRIES + first), width,
			  (uint8_t)(gen | KOS_VIEW_OPEN | KOS_VIEW_CODE));
	return (int)(uint8_t)((uint8_t)(index << 3) | gen);
}

/**
 * Scan live views naming object-table index. release=0 reports 1 at first
 * OPEN pin and otherwise zero without mutation; release!=0 invalidates all
 * matching generations, preserving last bits. Caller ensures object
 * identity/ownership and no open mappings before release mode; no
 * DAT/activation unwind occurs.
 */
static uint8_t xmem_views_drop(struct kos_view *view, uint8_t count, uint8_t index,
			       uint8_t release)
{
	uint8_t i;

	for (i = 0u; i < count; ++i, ++view) {
		if ((view->gen & KOS_VIEW_GEN_MASK) == 0u ||
		    view->object != index) {
			continue;
		}
		if (release == 0u) {
			if ((view->gen & KOS_VIEW_OPEN) != 0u) {
				return 1u;
			}
		} else {
			xmem_view_invalidate(view);
		}
	}
	return 0u;
}

/* Release causes continue the public operation numbers for shm_change. */
enum { SHM_DETACH = KOS_XMEM_NAME_WITHDRAW + 1, SHM_DROP, SHM_EXIT };

/** Only an exact single byte-mode page can enter the registry. */
static uint8_t shm_whole(const struct xmem_object *o)
{
	return o->requested == KOS_DAT_PAGE_SIZE && o->count == 1u &&
	       !o->flags && !o->seg && o->gen && o->gen < XMEM_GENERATIONS;
}

/* The native readers share these checked field positions with C.
 * Generation occupies the low three bits in both compact links and views. */
_Static_assert(sizeof(struct kos_view) == 13u && KOS_VIEW_MAX == 16u &&
	       __builtin_offsetof(struct kos_view, gen) == 0u &&
	       __builtin_offsetof(struct kos_view, pid) == 1u &&
	       __builtin_offsetof(struct kos_view, object) == 4u &&
	       KOS_VIEW_OPEN == 128u && KOS_VIEW_LAST_SHIFT == 3u &&
	       KOS_VIEW_GEN_MASK == 7u && KOS_EBUSY == 4, "local alias pins");
_Static_assert(SR_SHM_STRIDE == 18u && SR_OBJECT_SIZE == 26u &&
	       XMEM_MAX_OBJECTS == 32u && XMEM_GENERATIONS == 8u &&
	       XMEM_HANDLE_MAX == 0x01FFu &&
	       __builtin_offsetof(struct shm_entry, key) == 0u &&
	       SHM_PID == 128u && SHM_ALIAS == 3u && SHM_BOUND == 2u &&
	       KOS_XMEM_TYPE_RUNTIME == 1u && KOS_DAT_PAGE_SIZE == 8192u &&
	       __builtin_offsetof(struct xmem_object, used) == 0u &&
	       __builtin_offsetof(struct xmem_object, pid) == 1u &&
	       __builtin_offsetof(struct xmem_object, gen) == 2u &&
	       __builtin_offsetof(struct xmem_object, count) == 3u &&
	       __builtin_offsetof(struct xmem_object, flags) == 4u &&
	       __builtin_offsetof(struct xmem_object, type) == 5u &&
	       __builtin_offsetof(struct xmem_object, requested) == 6u &&
	       __builtin_offsetof(struct xmem_object, pages) == 8u &&
	       __builtin_offsetof(struct xmem_object, seg) == 24u &&
	       __builtin_offsetof(struct xmem_object, zone) == 25u,
	       "whole-page row checks");

/** Scan only the releasing PID's descriptors. A pin below another top
 * still counts. The commit pass follows a successful probe and exchange. */
static uint8_t shm_views(uint8_t index, uint8_t pid, uint8_t commit) __naked
{
	(void)index;
	(void)pid;
	(void)commit;
	__asm
	; Routine: shm_views
	; Entry: A=row, L=PID, stacked byte=0 probe or 1 commit (sdcccall 1).
	; Exit: A=EBUSY for a local pin on probe, otherwise zero. Pops byte.
	; Clobbers: AF/BC/DE/HL/IY. IX, alternates, IFF and mapping unchanged.
	; Stack: consumes argument, 2 bytes beyond the return word.
	; Phase 1: B counts descriptors. Keep row in C, PID in E, mode in D.
	ld	c,a
	ld	e,l
	pop	hl
	dec	sp
	pop	af
	push	hl
	ld	d,a
	ld	b,#16
	ld	hl,#_kos_views
	; Phase 2: reject dead or foreign descriptors before looking at pins.
00181$:
	ld	a,(hl)
	and	#7
	jr	z,00183$
	push	hl
	pop	iy
	ld	a,1 (iy)
	cp	e
	jr	nz,00183$
	ld	a,4 (iy)
	cp	c
	jr	nz,00183$
	ld	a,d
	or	a
	jr	nz,00182$
	bit	7,(hl)
	jr	z,00183$
	ld	a,#4
	ret
	; Phase 3: commit keeps the last generation for finite reuse.
00182$:
	ld	a,(hl)
	and	#7
	add	a,a
	add	a,a
	add	a,a
	ld	(hl),a
00183$:
	ld	a,l
	add	a,#13
	ld	l,a
	jr	nc,00184$
	inc	h
00184$:
	djnz	00181$
	xor	a
	ret
	__endasm;
}

/** Preflight the compact slot and its two row roles without any mutation.
 * The caller separately checks allocator custody before commit. */
static uint8_t shm_valid(uint8_t slot) __naked
{
	(void)slot;
	__asm
	; Routine: shm_valid
	; Entry: A=bounded slot 0..7. Manager CODE and DATA visible.
	; Exit: A=1 for a reciprocal binding, zero for any inconsistency.
	; Clobbers: AF/BC/DE/HL/IY. IX, alternates, IFF and mapping unchanged.
	; Stack: 8 extra bytes at the nested row probe, no IRQ callers.
	; Phase 1: IX addresses the slot, C holds its index. Resolve A first.
	push	ix
	ld	c,a
	add	a,a
	add	a,a
	add	a,a
	add	a,c
	add	a,a
	ld	e,a
	ld	d,#0
	ld	ix,#_shm_names
	add	ix,de
	ld	a,15 (ix)
	call	00194$
	jr	nz,00193$
	ld	a,0 (iy)
	dec	a
	jr	nz,00193$
	ld	a,5 (iy)
	cp	#3
	jr	nz,00193$
	ld	a,c
	or	#128
	cp	1 (iy)
	jr	nz,00193$
	ld	a,16 (ix)
	cp	25 (iy)
	jr	nz,00193$
	ld	b,9 (iy)
	or	a
	jr	nz,00191$
	; Phase 2: an orphan has no return tag or discoverable key.
	ld	a,0 (ix)
	or	b
	jr	nz,00193$
	jr	00192$
00191$:
	; A surviving source must point back to this slot and its PID must
	; agree with the return tag saved independently in the alias row.
	push	bc
	call	00194$
	pop	bc
	jr	nz,00193$
	ld	a,0 (iy)
	cp	#2
	jr	nz,00193$
	ld	a,5 (iy)
	dec	a
	jr	nz,00193$
	ld	a,1 (iy)
	cp	#7
	jr	nc,00193$
	inc	a
	cp	b
	jr	nz,00193$
	inc	c
	ld	a,25 (iy)
	cp	c
	jr	nz,00193$
00192$:
	ld	a,#1
	pop	ix
	ret
00193$:
	xor	a
	pop	ix
	ret
	; Shared row probe. A=compact cookie, IY=table + 26 * index on exit.
	; Return Z only for the exact generation and whole-page shape.
00194$:
	ld	b,a
	and	#7
	jr	nz,00195$
	inc	a
	ret
00195$:
	ld	e,a
	ld	a,b
	ld	b,e
	rrca
	rrca
	rrca
	and	#31
	ld	e,a
	ld	d,#0
	ld	l,e
	ld	h,d
	add	hl,hl
	add	hl,de
	add	hl,hl
	add	hl,hl
	add	hl,de
	add	hl,hl
	ld	de,#_xmem_table
	add	hl,de
	push	hl
	pop	iy
	ld	a,2 (iy)
	cp	b
	ret	nz
	ld	a,3 (iy)
	dec	a
	ret	nz
	ld	a,4 (iy)
	or	6 (iy)
	or	24 (iy)
	ret	nz
	ld	a,7 (iy)
	cp	#32
	ret	nz
	ld	a,8 (iy)
	cp	17 (ix)
	ret
	__endasm;
}

/** Find the canonical key held in staging, or the first reusable slot.
 * Discovery wins over capacity, so every occupied slot is considered. A
 * vacant slot with a residual link, page or name refuses a scan reaching it. */
static uint8_t shm_find(void) __naked
{
	__asm
	; Routine: shm_find
	; Entry: staging holds eight canonical key bytes, the first nonzero.
	;        Manager CODE and DATA visible.
	; Exit: A=0..7 matching slot, 8..15 first vacant slot + 8 without a
	;       match, 16 no match and no vacancy, 255 damaged vacant slot.
	; Clobbers: AF/BC/DE/HL/IY. IX, alternates, IFF and mapping unchanged.
	; Stack: 2 bytes beyond the return word, no IRQ callers.
	; Phase 1: IY walks the slots, B counts them down, C holds the result
	; when no name matches.
	ld	iy,#_shm_names
	ld	bc,#0x0810
00171$:
	ld	a,15 (iy)
	or	a
	jr	nz,00172$
	; Phase 2: a vacant slot must be clean. Keep only the first one.
	or	16 (iy)
	or	17 (iy)
	or	0 (iy)
	ld	a,#255
	ret	nz
	bit	4,c
	jr	z,00173$
	ld	a,#16
	sub	b
	ld	c,a
	jr	00173$
00172$:
	; Phase 3: leave at the first different byte. Names may share a long
	; prefix in every slot, so the eight steps are expanded in line.
	push	iy
	pop	hl
	ld	de,#_kos_user_copy_staging
	.rept	8
	ld	a,(de)
	cp	(hl)
	jr	nz,00173$
	inc	hl
	inc	de
	.endm
	ld	a,#8
	sub	b
	ret
00173$:
	ld	de,#18
	add	iy,de
	djnz	00171$
	ld	a,c
	ret
	__endasm;
}

/**
 * Change a count when a reference will remain. The caller already checked
 * membership for decrement. Validate reciprocal custody, check saturation
 * and confirm the allocator tag before the single count store.
 */
static uint8_t shm_count(uint8_t slot, uint8_t pid, uint8_t acquire)
{
	struct shm_entry *s = &shm_names[slot];
	uint8_t tag = SHM_TAG(s->alias >> 3);
	uint8_t n = s->refs[pid];

	if (acquire && n == 255u) {
		return KOS_ENOSPC;
	}
	if (!shm_valid(slot) || !kos_pages_exchange(s->page, tag, tag)) {
		return KOS_EINVAL;
	}
	s->refs[pid] = acquire ? n + 1u : n - 1u;
	return 0u;
}

/**
 * Apply one operation to an existing slot under the manager gate. Return
 * positive errno on refusal. Caller validates full handles before packing,
 * probes local pins for DROP or DETACH, and abandons views for EXIT.
 *
 * Walkthrough:
 * 1. Verify both row generations, direction of every link and page identity.
 * 2. Compute the prospective local count, discovery and source lifetime.
 * 3. Check or exchange custody before publishing any of those changes.
 */
static uint8_t shm_change(uint8_t slot, uint8_t pid, uint8_t op, uint8_t link)
{
	struct shm_entry *s;
	struct xmem_object *a, *src;
	uint8_t i, index, local, keep, owner, named, tag, drop;

	/* Phase 1. Packed links have exactly five row bits and three generation
	 * bits. An orphan has neither a source backlink nor a return tag. */
	if (slot >= SR_SHM_SLOTS) {
		return KOS_EINVAL;
	}
	s = &shm_names[slot];
	index = s->alias >> 3;
	if (!shm_valid(slot)) {
		return KOS_EINVAL;
	}
	local = s->refs[pid];
	tag = SHM_TAG(index);
	a = &xmem_table[index];
	src = &xmem_table[s->source >> 3];
	owner = a->pages[1];
	named = s->key[0];

	/* Phase 2. An exit can drop the source and its owner's acquisitions
	 * together. A local pin matters only on the last explicit detach. */
	drop = 0u;
	if (op == SHM_EXIT) {
		drop = owner == pid + 1u;
		local = 0u;
	} else if (op == SHM_DETACH) {
		if (!local || link != s->alias) {
			return KOS_EINVAL;
		}
		local = 0u;
	} else {
		if (owner != pid + 1u || link != s->source) {
			return KOS_EINVAL;
		}
		drop = op == SHM_DROP;
		named = 0u;
	}
	if (drop) {
		named = owner = 0u;
	}
	keep = named | local;
	for (i = 0u; !keep && i < PROCESS_TABLE_SIZE; ++i) {
		if (i != pid) {
			keep |= s->refs[i];
		}
	}
	if (!s->key[0] && !keep && !s->refs[pid]) {
		return KOS_EINVAL;
	}

	/* Phase 3. The checked exchange is the final fallible step. Releasing
	 * an orphan credits one page. A surviving source gets back its tag. */
	if (!kos_pages_exchange(s->page, tag, keep ? tag : owner)) {
		return KOS_EINVAL;
	}
	if (op == SHM_DETACH) {
		(void)shm_views(index, pid, 1u);
	}
	s->refs[pid] = local;
	if (!named && s->key[0]) {
		__builtin_memset(s->key, 0, sizeof(s->key));
	}
	if (drop) {
		src->used = 0u;
		a->zone = a->pages[1] = s->source = 0u;
	}
	if (!keep) {
		if (owner) {
			src->used = 1u;
			src->zone = 0u;
		}
		a->used = s->alias = s->source = s->page = 0u;
	}
	return 0u;
}

/** Snapshot and canonicalize a borrowed string in fixed staging. Return zero
 * for a bad address, character or length, or no terminator below common.
 * Caller holds the serialized gate and manager. Both maps survive DATA6
 * displacement. */
static uint8_t shm_key(uint16_t name)
{
	uint8_t *p = kos_user_copy_staging;
	uint8_t i, n = 9u;

	/* Admit the address before using the gate's saved caller image. The
	 * ninth byte can only be a terminator. */
	if (name < KOS_USER_BUFFER_BASE || name >= KOS_USER_BUFFER_END) {
		return 0u;
	}
	if (name > KOS_USER_BUFFER_END - 9u) {
		n = (uint8_t)(KOS_USER_BUFFER_END - name);
	}
	kos_driver_copy(kos_caller_map(), name, (const uint8_t *)0, (uint16_t)p, n);
	for (i = 0u; i < n; ++i) {
		uint8_t c = p[i];
		if (!c) {
			break;
		}
		if (c >= 'a' && c <= 'z') {
			c -= 32u;
		}
		if (!(c >= 'A' && c <= 'Z') && !(c >= '0' && c <= '9') && c != '_' && c != '.') {
			return 0u;
		}
		p[i] = c;
	}
	if (!i || i == n) {
		return 0u;
	}
	while (i < 8u) {
		p[i++] = 0u;
	}
	return 1u;
}

/**
 * Walkthrough:
 * 1. Validate the borrowed key and source against the current process.
 * 2. Resolve discovery before testing capacity. A blank key never matches.
 * 3. Claim a vacant alias row by changing custody, then fill both links.
 * No payload bytes are read, initialized or copied by publication.
 */
void kos_shm_named(uint16_t block)
{
	const struct kos_xmem_name_args *args = (const struct kos_xmem_name_args *)block;
	struct xmem_object *src = (struct xmem_object *)0, *a;
	struct shm_entry *s;
	uint8_t pid = process_current_pid();
	uint8_t i, index, op, err, link = 0u, slot;

	/* Phase 1. Complete validation before narrowing the source handle. */
	if (pid >= PROCESS_TABLE_SIZE || !kos_syscall_block_ok(block, sizeof(*args))) {
		goto invalid;
	}
	if (*kos_view_handler) {
		goto busy;
	}
	op = args->op;
	if (op < KOS_XMEM_NAME_PUBLISH || op > KOS_XMEM_NAME_WITHDRAW ||
	    args->reserved || !shm_key(args->name)) {
		goto invalid;
	}
	if (op != KOS_XMEM_NAME_OPEN) {
		src = xmem_lookup(args->source, pid);
		if (!src || src->type != KOS_XMEM_TYPE_RUNTIME || !shm_whole(src)) {
			goto invalid;
		}
		link = SHM_LINK(args->source >> 4, src->gen);
	} else if (args->source) {
		goto invalid;
	}

	/* Phase 2. An unnamed draining entry is occupied. */
	slot = shm_find();
	if (slot == 255u) {
		goto invalid;
	}
	if (slot < SR_SHM_SLOTS) {
		if (op == KOS_XMEM_NAME_PUBLISH) {
			kos_syscall_error(KOS_EEXIST);
			return;
		}
		err = op == KOS_XMEM_NAME_OPEN ? shm_count(slot, pid, 1u) :
			shm_change(slot, pid, op, link);
		if (err) {
			kos_syscall_error(err);
			return;
		}
		if (op == KOS_XMEM_NAME_OPEN) {
			link = shm_names[slot].alias;
			kos_syscall_success(((uint16_t)(link >> 3) << 4) | (link & 7u));
			return;
		}
		goto done;
	}
	if (op != KOS_XMEM_NAME_PUBLISH) {
		kos_syscall_error(KOS_ENOENT);
		return;
	}
	/* Phase 3. A second key cannot race a still-draining publication. */
	if (src->zone || src->used != 1u) {
		goto busy;
	}
	index = xmem_free_index(0u, XMEM_MAX_OBJECTS);
	if (slot == 2u * SR_SHM_SLOTS || index == 255u) {
		kos_syscall_error(KOS_ENOSPC);
		return;
	}
	/* Never grant a stale acquisition when reusing an empty slot. */
	slot -= SR_SHM_SLOTS;
	s = &shm_names[slot];
	for (i = 0u; i < PROCESS_TABLE_SIZE; ++i) {
		if (s->refs[i]) {
			goto invalid;
		}
	}
	if (!kos_pages_exchange(src->pages[0], pid + 1u, SHM_TAG(index))) {
		goto invalid;
	}
	a = &xmem_table[index];
	a->gen = a->gen >= 7u ? 1u : a->gen + 1u;
	a->pid = SHM_PID + slot;
	a->count = a->used = 1u;
	a->requested = KOS_DAT_PAGE_SIZE;
	a->seg = a->flags = 0u;
	a->zone = link;
	a->type = SHM_ALIAS;
	a->pages[0] = src->pages[0];
	a->pages[1] = pid + 1u;
	src->zone = slot + 1u;
	src->used = SHM_BOUND;
	s->source = link;
	s->page = a->pages[0];
	for (i = 0u; i < 8u; ++i) {
		s->key[i] = kos_user_copy_staging[i];
	}
	s->alias = SHM_LINK(index, a->gen);
done:
	kos_syscall_success(0);
	return;
busy:
	kos_syscall_error(KOS_EBUSY);
	return;
invalid:
	kos_syscall_error(KOS_EINVAL);
}

/**
 * Release shared rows after complete handle admission. An alias owns
 * counted local views. A bound source must pass its own busy check before
 * custody can change. On success only infallible invalidation remains.
 */
static uint8_t shm_release(struct xmem_object *obj, uint8_t index)
{
	uint8_t link = SHM_LINK(index, obj->gen);

	/* Phase 1. Alias ownership is local to the caller. */
	if (obj->type == SHM_ALIAS) {
		uint8_t pid = process_current_pid();
		uint8_t slot = obj->pid - SHM_PID;

		/* A damaged marker must never index the registry as a process. */
		if (slot >= SR_SHM_SLOTS || pid >= PROCESS_TABLE_SIZE) {
			return KOS_EINVAL;
		}
		/* xmem_lookup verified the link and positive count. */
		if (shm_names[slot].refs[pid] > 1u) {
			return shm_count(slot, pid, 0u);
		}
		if (shm_views(index, pid, 0u)) {
			return KOS_EBUSY;
		}
		return shm_change(slot, pid, SHM_DETACH, link);
	}
	/* Phase 2. A source may have its own view of the retained page. */
	if (obj->type != KOS_XMEM_TYPE_RUNTIME) {
		return KOS_EINVAL;
	}
	if (xmem_views_drop(kos_views, KOS_VIEW_MAX, index, 0u)) {
		return KOS_EBUSY;
	}
	/* Phase 3. Preserve every descriptor if custody validation fails. */
	if (shm_change(obj->zone - 1u, obj->pid, SHM_DROP, link)) {
		return KOS_EINVAL;
	}
	(void)xmem_views_drop(kos_views, KOS_VIEW_MAX, index, 1u);
	return 0u;
}

/**
 * Validate local ownership and route shared releases through checked
 * custody. Refuse a final release while a local view is open. Segment
 * objects are exit-only. No live mappings change.
 *
 * Implementation walkthrough:
 * 1. Resolve a full handle, then distinguish private and shared ownership.
 * 2. Probe private views without mutation.
 * 3. Invalidate prepared private descriptors before freeing the row.
 */
void kos_xmem_free(uint16_t block)
{
	struct kos_xmem_free_args *args = (struct kos_xmem_free_args *)block;
	struct xmem_object *obj;
	uint8_t index;

	/* Phase 1: Validate block and current-owner runtime object; loader segment
	 * lifetime is exit-only.
	 */
	if (!kos_syscall_block_ok(block, sizeof(*args))) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	/* A loader segment is released at exit only. */
	obj = xmem_lookup(args->handle, process_current_pid());
	if (!obj) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	index = (uint8_t)(args->handle >> 4);
	if (obj->type != KOS_XMEM_TYPE_RUNTIME || obj->zone || obj->used != 1u) {
		uint8_t err = shm_release(obj, index);

		if (err) {
			kos_syscall_error(err);
		} else {
			kos_syscall_success(0);
		}
		return;
	}
	/*
	 * An open view of the object keeps it: closing a view below the top
	 * of its zone would break the zone's order and live pointers.
	 */
	/* Phase 2: Probe every referring view first; EBUSY preserves all descriptors and
	 * object pages.
	 */
	if (xmem_views_drop(kos_views, KOS_VIEW_MAX, index, 0u) != 0u) {
		kos_syscall_error(KOS_EBUSY);
		return;
	}
	/* Phase 3: Invalidate prepared descriptors only after probe succeeds, then free
	 * pages/row.
	 */
	(void)xmem_views_drop(kos_views, KOS_VIEW_MAX, index, 1u);
	xmem_drop(index);
	kos_syscall_success(0);
}

/**
 * Validate reserved byte, owned handle, 24-bit offset and nonzero caller-
 * buffer range against rounded page capacity. Zero length permits end-of-
 * object offset and ignores buffer validity. Copy directly via object/caller
 * page lists and publish length; all checked refusals use EINVAL, no partial
 * failure is reported by copy primitive. Contents beyond requested size but
 * within allocated pages are accessible.
 *
 * Implementation walkthrough:
 * 1. Validate request and owned handle, preserving zero-length buffer exception.
 * 2. Derive object page/remainder from 24-bit offset and reject capacity overflow.
 * 3. Copy across stable object/caller page lists, then publish byte count; no
 * recoverable copy error.
 */
static void xmem_transfer(uint16_t block, uint8_t to_caller)
{
	struct kos_xmem_io_args *args = (struct kos_xmem_io_args *)block;
	struct xmem_object *obj;
	uint16_t within;
	uint16_t buffer;
	uint16_t length;
	uint8_t page;
	uint8_t left;
	uint8_t pages[XMEM_MAX_PAGES];

	/* Phase 1: Validate request and owned handle, preserving zero-length buffer
	 * exception.
	 */
	if (!kos_syscall_block_ok(block, sizeof(*args)) ||
	    args->reserved != 0u) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	obj = xmem_lookup(args->handle, process_current_pid());
	length = args->length;
	buffer = args->buffer;
	if (obj == (struct xmem_object *)0 ||
	    (length != 0u && !kos_syscall_buffer_ok(buffer, length)) ||
	    args->offset_high >= XMEM_IO_OFFSET_HIGH_LIMIT) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	/*
	 * offset >> 13 and offset & 1FFFh of the 24-bit offset; a high byte
	 * of 4 or more is past the largest object.
	 */
	/* Phase 2: Derive object page/remainder from 24-bit offset and reject capacity
	 * overflow.
	 */
	page = (uint8_t)((args->offset_high << 3) |
			 (args->offset >> KOS_DAT_PAGE_SHIFT));
	within = args->offset & (KOS_DAT_PAGE_SIZE - 1u);
	/* A page past the object wraps the unsigned difference to 225..255. */
	left = (uint8_t)(obj->count - page);
	if (left > XMEM_MAX_PAGES ||
	    (left == 0u && (within != 0u || length != 0u))) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	if (left < 8u &&
	    length > (uint16_t)(((uint16_t)left << KOS_DAT_PAGE_SHIFT) -
				within)) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	/* Phase 3: Copy across stable object/caller page lists, then publish byte count;
	 * no recoverable copy error.
	 */
	if (length == 0u) {
		kos_syscall_success(0);
		return;
	}
	/*
	 * Capture the page-list suffix before copy hides manager DATA.
	 * The nonempty transfer has page < obj->count, so left is 1..16.
	 * Its copy-map index zero corresponds to the validated object page.
	 */
	__builtin_memcpy(pages, obj->pages + page, left);

	if (to_caller != 0u) {
		kos_driver_copy(pages, within, kos_caller_map(),
			       buffer, length);
	} else {
		kos_driver_copy(kos_caller_map(), buffer, pages,
			       within, length);
	}
	kos_syscall_success(length);
}

/**
 * Invoke shared transfer with object as source and caller map as destination.
 * Shared implementation owns validation, copy-window effects and result
 * publication.
 */
void kos_xmem_read(uint16_t block)
{
	xmem_transfer(block, 1u);
}

/**
 * Invoke shared transfer with caller map as source and owned object as
 * destination. Shared implementation owns validation, copy-window effects and
 * result publication.
 */
void kos_xmem_write(uint16_t block)
{
	xmem_transfer(block, 0u);
}

/**
 * Validate block/owned handle/output then copy eight-byte
 * requested/allocated/flags/type record to caller mapping. Allocated is in
 * pages for UNITS, bytes otherwise. Publish zero/EINVAL; record is stable
 * stack storage across page-copy windows, no activation occurs.
 */
void kos_xmem_info(uint16_t block)
{
	struct kos_xmem_info_args *args = (struct kos_xmem_info_args *)block;
	struct xmem_object *obj;
	uint8_t record[8];
	uint16_t allocated;

	if (!kos_syscall_block_ok(block, sizeof(*args)) ||
	    !kos_syscall_buffer_ok(args->buffer,
				   (uint16_t)sizeof(struct kos_xmem_info))) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	obj = xmem_lookup(args->handle, process_current_pid());
	if (obj == (struct xmem_object *)0) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	allocated = ((obj->flags & KOS_XMEM_FLAG_UNITS) != 0u)
		? obj->count
		: (uint16_t)((uint16_t)obj->count << KOS_DAT_PAGE_SHIFT);
	record[0] = (uint8_t)obj->requested;
	record[1] = (uint8_t)(obj->requested >> 8);
	record[2] = (uint8_t)allocated;
	record[3] = (uint8_t)(allocated >> 8);
	record[4] = obj->flags;
	record[5] = 0u;
	record[6] = obj->type;
	record[7] = 0u;
	kos_driver_copy((const uint8_t *)0, (uint16_t)record, kos_caller_map(),
		       args->buffer, (uint16_t)sizeof(record));
	kos_syscall_success(0);
}

/**
 * Find current pid segment by container id and serialize size/kind/loaded
 * state/object handle/zone/link base and matching pinned CODE view id.
 * Missing segment or invalid output returns EINVAL; successful record copy
 * publishes zero. Uses process plan for bound base and leaves maps/ownership
 * unchanged.
 *
 * Implementation walkthrough:
 * 1. Validate output/block then resolve owned segment id; refusals write no
 * record.
 * 2. Serialize segment identity, requested segment size and zone-base
 * relationship.
 * 3. Find the segment pinned CODE view without activating it.
 * 4. Copy stable stack record to caller map and publish success.
 */
void kos_seg_info(uint16_t block)
{
	struct kos_seg_info_args *args = (struct kos_seg_info_args *)block;
	struct xmem_object *obj;
	struct kos_view *view = kos_views;
	uint8_t record[sizeof(struct kos_seg_info)];
	uint8_t pid = process_current_pid();
	uint8_t index = 0u;
	uint8_t i;

	/* Phase 1: Validate output/block then resolve owned segment id; refusals write no
	 * record.
	 */
	if (!kos_syscall_block_ok(block, sizeof(*args)) ||
	    !kos_syscall_buffer_ok(args->buffer,
				   (uint16_t)sizeof(struct kos_seg_info))) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	obj = xmem_segment_find(pid, args->segment, &index);
	if (obj == (struct xmem_object *)0) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	/* Phase 2: Serialize segment identity, requested segment size and zone-base
	 * relationship.
	 */
	record[0] = (uint8_t)obj->requested;
	record[1] = (uint8_t)(obj->requested >> 8);
	record[2] = XMEM_SEG_KIND(obj->seg);
	record[3] = KOS_SEG_STATE_LOADED;
	record[4] = (uint8_t)((uint8_t)(index << 4) | obj->gen);
	record[5] = (uint8_t)(index >> 4);
	record[6] = obj->zone;
	record[7] = 0u;
	record[8] = 0u;
	record[9] = (obj->zone != 0u)
		? (uint8_t)(EXE_ZONE_FIRST(kos_zone_state[pid]
						   .plan[obj->zone - 1u]) << 5)
		: 0u;
	record[10] = 0u;
	record[11] = 0u;
	/* Phase 3: Find the segment pinned CODE view without activating it. */
	for (i = 0u; i < KOS_VIEW_MAX; ++i, ++view) {
		if ((view->gen & KOS_VIEW_GEN_MASK) != 0u &&
		    (view->gen & KOS_VIEW_CODE) != 0u && view->pid == pid &&
		    view->object == index) {
			record[7] = (uint8_t)((uint8_t)(i << 3) |
					      (view->gen & KOS_VIEW_GEN_MASK));
		}
	}
	/* Phase 4: Copy stable stack record to caller map and publish success. */
	kos_driver_copy((const uint8_t *)0, (uint16_t)record, kos_caller_map(),
		       args->buffer, (uint16_t)sizeof(record));
	kos_syscall_success(0);
}

/**
 * Validate owned object, DATA zone and nonempty span/offset; reserve a free
 * descriptor without mapping it. Fill full-zone backing from object then home
 * pages, clamp returned span to object/zone remainder, publish
 * id/address/span. EINVAL/ENOSPC return before live generation publication.
 * Prepared descriptor lifetime ends at release/object free/process exit; OPEN
 * state is established separately by RST28.
 *
 * Implementation walkthrough:
 * 1. Validate caller identity/window and resolve object plus declared DATA-zone
 * plan.
 * 2. Check object page and free view availability before mutating descriptor
 * storage.
 * 3. Fill zone-width page references, padding beyond object remainder with home
 * backing.
 * 4. Clamp returned span by zone/object remainder; requested span may be
 * shortened.
 * 5. Publish prepared generation, address/span and result id; DAT remains
 * untouched.
 */
static void kos_view_prepare(uint16_t block)
{
	struct kos_view_prepare_args *args =
		(struct kos_view_prepare_args *)block;
	struct xmem_object *obj;
	struct kos_view *view;
	const uint8_t *own;
	uint8_t pid = process_current_pid();
	uint8_t zone;
	uint8_t plan;
	uint8_t first;
	uint8_t width;
	uint8_t page;
	uint8_t left;
	uint8_t index;
	uint8_t gen;
	uint8_t i;
	uint16_t within;
	uint16_t span;
	uint16_t limit;

	/* Phase 1: Validate caller identity/window and resolve object plus declared
	 * DATA-zone plan.
	 */
	if (!kos_syscall_block_ok(block, sizeof(*args)) ||
	    pid >= PROCESS_TABLE_SIZE) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	zone = (uint8_t)(args->zone - 1u);
	span = args->length;
	within = args->offset;
	obj = xmem_lookup(args->handle, pid);
	plan = (zone < KOS_ZONES_MAX) ? kos_zone_state[pid].plan[zone] : 0u;
	/*
	 * A DATA zone only (a CODE zone shows the loader's views), and an
	 * offset below 128 KiB, the largest object, before it is narrowed to
	 * a page index.
	 */
	if (obj == (struct xmem_object *)0 ||
	    EXE_ZONE_USE(plan) != EXE_ZONE_USE_DATA || span == 0u ||
	    args->offset_high >= 2u) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	/* Phase 2: Check object page and free view availability before mutating
	 * descriptor storage.
	 */
	page = (uint8_t)((args->offset_high << 3) |
			 (within >> KOS_DAT_PAGE_SHIFT));
	if (page >= obj->count) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	index = xmem_view_free(kos_views, 0u, KOS_VIEW_MAX);
	if (index == KOS_VIEW_MAX) {
		kos_syscall_error(KOS_ENOSPC);
		return;
	}
	/* Phase 3: Fill zone-width page references, padding beyond object remainder with
	 * home backing.
	 */
	view = &kos_views[index];
	first = EXE_ZONE_FIRST(plan);
	width = EXE_ZONE_COUNT(plan);
	within &= KOS_DAT_PAGE_SIZE - 1u;
	left = (uint8_t)(obj->count - page);
	own = &kos_dat_images[pid][first];
	for (i = 0u; i < width; ++i) {
		view->pages[i] = (i < left) ? obj->pages[page + i] : own[i];
	}
	/* The span: the length, then the zone's end, then the object's. */
	/* Phase 4: Clamp returned span by zone/object remainder; requested span may be
	 * shortened.
	 */
	if (left > width) {
		left = width;
	}
	limit = (uint16_t)(((uint16_t)left << KOS_DAT_PAGE_SHIFT) - within);
	if (span > limit) {
		span = limit;
	}
	/* Phase 5: Publish prepared generation, address/span and result id; DAT remains
	 * untouched.
	 */
	gen = xmem_view_gen(view);
	xmem_view_publish(view, pid, (uint8_t)(zone + 1u),
			  (uint8_t)(args->handle >> 4),
			  (uint8_t)(KOS_DAT_ENTRIES + first), width, gen);
	args->address = (uint16_t)(((uint16_t)first << KOS_DAT_PAGE_SHIFT) |
				   within);
	args->span = span;
	kos_syscall_success((uint16_t)((uint16_t)(index << 3) | gen));
}

/**
 * Validate view id/generation/current owner and reserved byte. EBUSY refuses
 * OPEN descriptors; otherwise preserve last-generation bits while
 * invalidating id, then publish zero. No DAT operation or page release;
 * EINVAL covers invalid block/id/owner.
 */
static void kos_view_release(uint16_t block)
{
	struct kos_view_release_args *args =
		(struct kos_view_release_args *)block;
	struct kos_view *view;
	uint8_t id;

	if (!kos_syscall_block_ok(block, sizeof(*args)) ||
	    args->reserved != 0u) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	id = args->view;
	view = &kos_views[(id >> 3) & (KOS_VIEW_MAX - 1u)];
	if ((id & KOS_VIEW_GEN_MASK) == 0u || id >= (KOS_VIEW_MAX << 3) ||
	    (view->gen & KOS_VIEW_GEN_MASK) != (id & KOS_VIEW_GEN_MASK) ||
	    view->pid != process_current_pid()) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	if ((view->gen & KOS_VIEW_OPEN) != 0u) {
		kos_syscall_error(KOS_EBUSY);
		return;
	}
	xmem_view_invalidate(view);
	kos_syscall_success(0);
}

/**
 * Route view prepare/release and XMEM/segment-info requests to validating
 * bodies. An unassigned number publishes ENOSYS. No local mapping or allocation; each selected body owns
 * result state.
 *
 * Implementation walkthrough:
 * 1. Select descriptor-lifecycle or object/segment operation without acquiring
 * local
 * resources.
 * 2. Delegate raw block to one validating body; prepare is independent of OPEN
 * activation.
 * 3. Reject unassigned selectors with ENOSYS.
 */
void kos_xmem_dispatch(uint8_t number, uint16_t block)
{
	/* Phase 1: Select descriptor-lifecycle or object/segment operation without
	 * acquiring local resources.
	 */
	switch (number) {
	/* Phase 2: Delegate raw block to one validating body; prepare is independent of
	 * OPEN activation.
	 */
	case KOS_SYSCALL_VIEW_PREPARE:
		kos_view_prepare(block);
		return;
	case KOS_SYSCALL_VIEW_RELEASE:
		kos_view_release(block);
		return;
	case KOS_SYSCALL_XMEM_ALLOC:
		kos_xmem_alloc(block);
		return;
	case KOS_SYSCALL_XMEM_FREE:
		kos_xmem_free(block);
		return;
	case KOS_SYSCALL_XMEM_READ:
		kos_xmem_read(block);
		return;
	case KOS_SYSCALL_XMEM_WRITE:
		kos_xmem_write(block);
		return;
	case KOS_SYSCALL_XMEM_INFO:
		kos_xmem_info(block);
		return;
	case KOS_SYSCALL_XMEM_NAME:
		kos_shm_named(block);
		return;
	case KOS_SYSCALL_SEG_INFO:
		kos_seg_info(block);
		return;
	/* Phase 3: Reject unassigned selectors with ENOSYS.
	 */
	default:
		kos_syscall_error(KOS_ENOSYS);
		return;
	}
}

/**
 * Drain departing acquisitions and retire owned rows. Teardown
 * must first invalidate that pid views/activations and arrange that its
 * mapping is abandoned. No live-map restoration or provider/device close is
 * performed. First check shared custody, then discard private rows.
 * A refusal must reach panic before the PID sweep or slot reuse.
 */
int kos_xmem_release_process(uint8_t pid)
{
	uint8_t index;
	struct shm_entry *s = shm_names;

	/* Check every retained tag, even when this PID has no membership.
	 * A damaged tag could otherwise be mistaken for a home page below. */
	for (index = 0u; index < SR_SHM_SLOTS; ++index, ++s) {
		if ((s->alias || s->page) && shm_change(index, pid, SHM_EXIT, 0u)) {
			return -KOS_EINVAL;
		}
	}
	/* Any remaining bound owner indicates a broken registry link. */
	for (index = 0u; index < XMEM_MAX_OBJECTS; ++index) {
		if (xmem_table[index].used != 0u &&
		    xmem_table[index].pid == pid) {
			struct xmem_object *o = &xmem_table[index];
			if (o->used != 1u || (o->type == KOS_XMEM_TYPE_RUNTIME && o->zone)) {
				return -KOS_EINVAL;
			}
			xmem_drop(index);
		}
	}
	return 0;
}

/**
 * Invalidate pid activations, then all its live view generations, then clear
 * zone plan/tops. Lifecycle caller arranges mapping abandonment; this is
 * metadata teardown, not a normal close/unwind through live user mappings.
 * Object pages must be released afterwards.
 *
 * Implementation walkthrough:
 * 1. Invalidate pid CODE activation records before discarding view references.
 * 2. Invalidate each owned descriptor while retaining last-generation bits.
 * 3. Clear zone plan/tops after descriptors; lifecycle separately abandons maps
 * and
 * frees objects.
 */
void kos_view_release_process(uint8_t pid)
{
	struct kos_view *view = kos_views;
	uint8_t i;

	/* Phase 1: Invalidate pid CODE activation records before discarding view
	 * references.
	 */
	kos_act_release_process(pid);
	/* Phase 2: Invalidate each owned descriptor while retaining last-generation bits. */
	for (i = 0u; i < KOS_VIEW_MAX; ++i, ++view) {
		if ((view->gen & KOS_VIEW_GEN_MASK) != 0u && view->pid == pid) {
			view->gen = (uint8_t)((view->gen & KOS_VIEW_GEN_MASK) <<
					      KOS_VIEW_LAST_SHIFT);
		}
	}
	/* Phase 3: Clear zone plan/tops after descriptors; lifecycle separately abandons
	 * maps and frees objects.
	 */
	kos_zone_plan_set(pid, (const uint8_t *)0);
}

/**
 * For valid current pid, remove contiguous handler DATA views from each zone
 * top, retaining prepared generations, predecessor views and interrupted CODE
 * activations. Patch saved caller image to predecessor/home backing before
 * retargeting view pointers. Caller is valid event-return scope, serialized
 * with foreground suspended; no object/page release.
 *
 * Implementation walkthrough:
 * 1. Inspect each current-pid zone top while interrupted foreground is suspended.
 * 2. Strip contiguous handler DATA views; stop before foreground view or CODE
 * activation.
 * 3. Leave unaffected zones unchanged; patch affected caller mapping to
 * predecessor/home pages.
 * 4. Retarget home pointers after all zone stack heads and saved mappings agree.
 */
void kos_view_handler_close(uint8_t pid)
{
	uint8_t *top = kos_zone_state[pid].top;
	uint8_t zone;

	/* Phase 1: Inspect each current-pid zone top while interrupted foreground is
	 * suspended.
	 */
	for (zone = 0u; zone < KOS_ZONES_MAX; ++zone) {
		struct kos_view *view = (struct kos_view *)0;
		uint8_t id = top[zone];

		/* Phase 2: Strip contiguous handler DATA views; stop before foreground view or
		 * CODE activation.
		 */
		while (id != 0u && id < KOS_ACT_COOKIE) {
			struct kos_view *open = &kos_views[id >> 3];

			if ((open->gen & KOS_VIEW_HANDLER) == 0u) {
				break;
			}
			open->gen &= KOS_VIEW_GEN_MASK;
			view = open;
			id = open->below;
		}
		/* Phase 3: Leave unaffected zones unchanged; patch affected caller mapping to
		 * predecessor/home pages.
		 */
		if (view == (struct kos_view *)0) {
			continue;
		}
		top[zone] = id;
		kos_caller_patch(view->entry, view->count,
				 (id != 0u) ? kos_views[id >> 3].pages
					    : kos_dat_running + (view->entry -
								 KOS_DAT_ENTRIES));
	}
	/* Phase 4: Retarget home pointers after all zone stack heads and saved mappings
	 * agree.
	 */
	kos_view_home();
}

/**
 * Return physical SRAM page for live owned handle and in-range object page;
 * otherwise zero sentinel. Bound sources and aliases are never eligible
 * for takeover. Borrowed value remains valid only while object
 * survives. Used to validate personality list before abandoning object
 * ownership; no DAT write.
 */
uint8_t kos_xmem_page(uint16_t handle, uint8_t page, uint8_t pid)
{
	struct xmem_object *obj = xmem_lookup(handle, pid);

	if (obj == (struct xmem_object *)0 || obj->type == SHM_ALIAS ||
	    (obj->type == KOS_XMEM_TYPE_RUNTIME && (obj->zone || obj->used != 1u)) ||
	    page >= obj->count) {
		return 0u;
	}
	return obj->pages[page];
}

/** Check a subspan without overflow, allowing empty one-past-end spans. */
static uint8_t system_span_ok(uint16_t limit, uint16_t offset, uint16_t length)
{
	return offset <= limit && length <= limit - offset;
}

/** Require a direct operand to survive every system CODE or DATA remap. */
static uint8_t system_buffer_ok(uint16_t address, uint16_t length)
{
	return address >= 0x2000u && address < 0x6000u && length <= 0x6000u - address;
}

/** Prepare a one-page DATA6 descriptor in the mutable system range. */
static int system_prepare(struct kos_view *views, uint8_t object, uint16_t offset,
			  uint16_t length, uint8_t *id)
{
	struct xmem_object *obj = &xmem_table[object];
	struct kos_view *view;
	uint8_t slot;
	uint8_t gen;
	uint8_t i;

	if (length == 0u || !system_span_ok(obj->requested, offset, length) ||
	    length > KOS_DAT_PAGE_SIZE - (offset & (KOS_DAT_PAGE_SIZE - 1u))) {
		return -KOS_EINVAL;
	}
	slot = xmem_view_free(views, SR_PINNED_MAX, SR_VIEW_MAX);
	if (slot == SR_VIEW_MAX) {
		return -KOS_ENOSPC;
	}
	view = &views[slot];
	gen = xmem_view_gen(view);
	view->pages[0] = obj->pages[offset >> KOS_DAT_PAGE_SHIFT];
	for (i = 1u; i < KOS_VIEW_PAGES; ++i) {
		view->pages[i] = 0u;
	}
	xmem_view_publish(view, SR_OWNER, 3u, object, 6u, 1u, gen);
	*id = (uint8_t)((slot << 3) | gen);
	return 0;
}

/**
 * Preflight retirement against visible and obscured descriptors and verify
 * that each distinct backing page can actually be freed.
 */
static uint8_t system_retirable(struct kos_view *views, uint8_t index)
{
	const struct xmem_object *obj = &xmem_table[index];
	uint8_t i;
	uint8_t j;

	if (obj->type != KOS_XMEM_TYPE_RUNTIME ||
	    obj->count == 0u || obj->count > XMEM_MAX_PAGES ||
	    xmem_views_drop(views, SR_VIEW_MAX, index, 0u) != 0u) {
		return 0u;
	}
	for (i = 0u; i < obj->count; ++i) {
		uint8_t page = (uint8_t)(obj->pages[i] - KOS_DAT_SRAM_FIRST);
		if (page >= KOS_DAT_SRAM_PAGES ||
		    kos_page_owner[page] != KOS_PAGE_OWNER_NUCLEUS) {
			return 0u;
		}
		for (j = 0u; j < i; ++j) {
			if (obj->pages[i] == obj->pages[j]) {
				return 0u;
			}
		}
	}
	return 1u;
}

/** Invalidate views on a preflighted row before freeing its pages. */
static void kos_xmem_system_retire(struct kos_view *views, uint8_t index)
{
	(void)xmem_views_drop(views, SR_VIEW_MAX, index, 1u);
	xmem_drop(index);
}

/** Recheck the stable owner word and previous handle before publication. */
static uint8_t kos_xmem_system_expected(const struct kos_xmem_system_request *req,
				 const struct xmem_object *old)
{
	return *req->owner == req->expected &&
	       (old == (const struct xmem_object *)0 ||
		system_lookup(req->expected) == old);
}

/** Publish the prepared handle to the caller's stable word. */
static void kos_xmem_system_publish(volatile uint16_t *owner, uint16_t handle)
{
	*owner = handle;
}

/**
 * Stage a replacement beside the previous object and publish only after the
 * new descriptor and old retirement are preflighted.
 *
 * Phase 1 validates spans and borrowed sources. Phase 2 allocates and fills
 * new backing using stack page lists. Phase 3 prepares the view, verifies
 * ownership, and either publishes then retires or discards staging.
 */
static int system_replace(struct kos_view *views,
			  struct kos_xmem_system_request *req)
{
	struct xmem_object *old = system_lookup(req->expected);
	uint8_t old_index = (uint8_t)(req->expected >> 4);
	uint8_t index;
	uint8_t view;
	uint8_t src[XMEM_MAX_PAGES];
	uint8_t dst[XMEM_MAX_PAGES];
	uint8_t i;
	int result;
	uint8_t count = (uint8_t)((req->size + KOS_DAT_PAGE_SIZE - 1u) >>
				  KOS_DAT_PAGE_SHIFT);

	/* Phase 1: Validate stable storage and all source and destination spans. */
	if (!system_buffer_ok((uint16_t)req->owner, 2u) || *req->owner != req->expected ||
	    (old == (struct xmem_object *)0 && req->expected != 0u) ||
	    req->size == 0u || req->size > KOS_XMEM_MAX_OBJECT ||
	    req->preserve > req->size ||
	    req->preserve > (old == (struct xmem_object *)0 ? 0u : old->requested) ||
	    req->header_length > req->size ||
	    (req->header_length != 0u &&
	      !system_buffer_ok((uint16_t)req->header, req->header_length)) ||
	    !system_span_ok(req->size, req->append_offset, req->append)) {
		return -KOS_EINVAL;
	}
	if (req->append != 0u) {
		if (req->source_count == 0u || req->source_count > 7u ||
		    !system_buffer_ok((uint16_t)req->source, req->source_count) ||
		    !system_span_ok((uint16_t)req->source_count << KOS_DAT_PAGE_SHIFT,
				    req->source_offset, req->append)) {
			return -KOS_EINVAL;
		}
		for (i = 0u; i < req->source_count; ++i) {
			if (req->source[i] >= KOS_DAT_ROM_PAGES) {
				return -KOS_EINVAL;
			}
		}
	}
	/* Phase 2: Fill new backing without changing the old row. */
	index = xmem_free_index(XMEM_MAX_OBJECTS + SR_BOOT_OBJECTS, SR_OBJECT_MAX);
	if (index == 0xFFu || xmem_take(index, KOS_PAGE_PID_NUCLEUS, count, req->size) != 0) {
		return -KOS_ENOSPC;
	}
	xmem_table[index].type = KOS_XMEM_TYPE_RUNTIME;
	xmem_table[index].flags = 0u;
	for (i = 0u; i < count; ++i) {
		dst[i] = xmem_table[index].pages[i];
	}
	kos_driver_zero(dst, 0u, req->size);
	if (req->preserve != 0u) {
		for (i = 0u; i < old->count; ++i) {
			src[i] = old->pages[i];
		}
		kos_driver_copy(src, 0u, dst, 0u, req->preserve);
	}
	if (req->header_length != 0u) {
		kos_driver_copy((const uint8_t *)0, (uint16_t)req->header,
				dst, 0u, req->header_length);
	}
	if (req->append != 0u) {
		for (i = 0u; i < req->source_count; ++i) {
			src[i] = req->source[i];
		}
		kos_driver_copy(src, req->source_offset, dst, req->append_offset, req->append);
	}
	/* Phase 3: Prepare and preflight retirement before publishing the owner. */
	result = system_prepare(views, index, 0u, 1u, &view);
	if (result != 0) {
		goto rollback;
	}
	if (old != (struct xmem_object *)0 && !system_retirable(views, old_index)) {
		result = -KOS_EBUSY;
		goto rollback;
	}
	if (!kos_xmem_system_expected(req, old)) {
		result = -KOS_EINVAL;
		goto rollback;
	}
	/* The rest is serialized foreground publication and non-failing retirement. */
	kos_xmem_system_publish(req->owner, ((uint16_t)index << 4) | xmem_table[index].gen);
	if (old != (struct xmem_object *)0) {
		kos_xmem_system_retire(views, old_index);
	}
	req->view = view;
	return 0;

rollback:
	kos_xmem_system_retire(views, index);
	return result;
}

/**
 * Run a management request under admitted manager CODE and DATA.
 * Validate the handle before read, preparation, release or retirement.
 * Public syscall dispatch has its own entry path before this frame.
 *
 * Implementation walkthrough:
 * 1. Route replacement through staging and owner publication.
 * 2. Resolve the selected object before checking operation-specific bounds.
 * 3. Copy through stable page lists, prepare/release a view, or preflight
 *    retirement before clearing the owner and freeing pages.
 */
static int system_manage(struct kos_xmem_system_request *req)
{
	struct kos_view *views = kos_system_views();
	uint8_t index;
	struct xmem_object *obj;
	struct kos_view *view;
	uint8_t map[XMEM_MAX_PAGES];
	uint8_t i;
	int rc;

	/* Phase 1: Replacement has its own old-plus-new lifetime. */
	if (req->op == KOS_XMEM_SYSTEM_REPLACE) {
		return system_replace(views, req);
	}
	if (req->op == KOS_XMEM_MANAGER_PROCESS_RELEASE) {
		if (req->view >= PROCESS_TABLE_SIZE) {
			return -KOS_EINVAL;
		}
		kos_view_release_process(req->view);
		return kos_xmem_release_process(req->view);
	}
	if (req->op == KOS_XMEM_MANAGER_SEGMENT_ALLOC) {
		return kos_xmem_segment_alloc(req->view, (uint8_t)req->expected,
			(uint8_t)(req->offset >> 8), (uint8_t)req->offset, req->size, req->buffer);
	}
	if (req->op == KOS_XMEM_MANAGER_CODE_VIEW) {
		return kos_xmem_code_view(req->view, (uint8_t)req->expected);
	}
	if (req->op == KOS_XMEM_MANAGER_PERSONALITY_MAP) {
		const struct kos_personality_page *list =
			(const struct kos_personality_page *)req->source;

		for (i = 0u; i < KOS_PERSONALITY_PAGES; ++i) {
			uint8_t page = kos_xmem_page(list[i].handle, list[i].page, req->view);

			if (page == 0u || list[i].reserved != 0u) {
				return -KOS_EINVAL;
			}
			req->buffer[i] = page;
		}
		return 0;
	}
	if (req->op == KOS_XMEM_MANAGER_HANDLER_CLOSE) {
		if (req->view >= PROCESS_TABLE_SIZE) {
			return -KOS_EINVAL;
		}
		kos_view_handler_close(req->view);
		return 0;
	}
	/* Phase 2: Resolve the live row before reading or mutating it. */
	index = (uint8_t)(req->expected >> 4);
	obj = system_lookup(req->expected);
	if (obj == (struct xmem_object *)0) {
		return -KOS_EINVAL;
	}
	/* Phase 3: Check the requested operation before publishing any result. */
	switch (req->op) {
	case KOS_XMEM_SYSTEM_READ:
		if (!system_span_ok(obj->requested, req->offset, req->length) ||
		    (req->length != 0u &&
		     !system_buffer_ok((uint16_t)req->buffer, req->length))) {
			return -KOS_EINVAL;
		}
		if (req->length == 0u) {
			return 0;
		}
		for (i = 0u; i < obj->count; ++i) {
			map[i] = obj->pages[i];
		}
		kos_driver_copy(map, req->offset, (const uint8_t *)0,
				(uint16_t)req->buffer, req->length);
		return 0;
	case KOS_XMEM_SYSTEM_PREPARE:
		rc = system_prepare(views, index, req->offset, req->length, &req->view);
		if (rc == 0) {
			req->buffer = (uint8_t *)(0xC000u |
				(req->offset & (KOS_DAT_PAGE_SIZE - 1u)));
		}
		return rc;
	case KOS_XMEM_SYSTEM_RELEASE:
		i = req->view >> 3;
		if (i < SR_PINNED_MAX || i >= SR_VIEW_MAX) {
			return -KOS_EINVAL;
		}
		view = &views[i];
		if ((req->view & KOS_VIEW_GEN_MASK) == 0u ||
		    (view->gen & KOS_VIEW_GEN_MASK) != (req->view & KOS_VIEW_GEN_MASK) ||
		    view->object != index || view->pid != SR_OWNER) {
			return -KOS_EINVAL;
		}
		if ((view->gen & KOS_VIEW_OPEN) != 0u) {
			return -KOS_EBUSY;
		}
		xmem_view_invalidate(view);
		return 0;
	case KOS_XMEM_SYSTEM_FREE:
		if (req->owner != (volatile uint16_t *)0 &&
		    (!system_buffer_ok((uint16_t)req->owner, 2u) || *req->owner != req->expected)) {
			return -KOS_EINVAL;
		}
		if (!system_retirable(views, index)) {
			return -KOS_EBUSY;
		}
		if (req->owner != (volatile uint16_t *)0) {
			kos_xmem_system_publish(req->owner, 0u);
		}
		kos_xmem_system_retire(views, index);
		return 0;
	default:
		return -KOS_EINVAL;
	}
}

/**
 * Dispatch a gate-admitted XMEM request. Public syscalls publish their own
 * result and need no system-view lookup or management scratch frame.
 * Other selectors retain the native manager's return and ownership rules.
 */
int kos_xmem_system_manage(struct kos_xmem_system_request *req)
{
	if (req->op == KOS_XMEM_MANAGER_DISPATCH) {
		kos_xmem_dispatch(req->view, req->offset);
		return 0;
	}
	return system_manage(req);
}
