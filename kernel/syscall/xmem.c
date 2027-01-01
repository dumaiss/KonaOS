/*
 * KonaOS extended-memory, segment and view syscalls.
 *
 * Objects are process-owned lists of 8 KiB pages or counted whole-page
 * acquisitions. Allocation counts bytes or KOS_XMEM_FLAG_UNITS. I/O uses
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
struct xmem_object xmem_table[SR_OBJECT_MAX - SR_APPLICATION_OBJECTS];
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

/* Each manager byte records the last allocated generation for one process
 * and slot. Bit 7 publishes a live row. Empty backing can be reclaimed
 * immediately without exposing old contents or repeating the last tag. */
#define LOCAL_LIVE 0x80u
struct private_directory {
	struct table_page groups[SR_TABLE_PAGES];
	uint8_t state[SR_PROCESSES][SR_APPLICATION_OBJECTS];
};
struct private_directory private_objects;
_Static_assert(sizeof(struct private_directory) ==
	       SR_TABLE_PAGES * TABLE_SIZE + SR_PROCESSES * SR_APPLICATION_OBJECTS,
	       "boot clear must cover both directory and generation history");
_Static_assert(SR_TABLES_PER_PAGE * SR_APPLICATION_OBJECTS * SR_OBJECT_SIZE <=
	       KOS_DAT_PAGE_SIZE, "object tables must stay within DATA6");

/** Check both ends of the process-to-table link before a row transfer
 * or retirement. The four directory entries are independent of handle
 * capacity. A damaged slot or allocator tag must never select a new page. */
static struct table_page *private_group(uint8_t pid)
{
	uint8_t page = PROCESS(pid).object_page, slot = PROCESS(pid).object_slot;
	uint8_t i;
	if (page < KOS_DAT_SRAM_FIRST || slot >= SR_TABLES_PER_PAGE ||
	    kos_page_owner[page - KOS_DAT_SRAM_FIRST] != KOS_PAGE_OWNER_NUCLEUS) return 0;
	for (i = 0; i < SR_TABLE_PAGES; ++i) {
		struct table_page *group = &private_objects.groups[i];
		if (group->page == page && group->owners[slot] == pid + 1u) return group;
	}
	return 0;
}

/**
 * Check the selected partial group before attaching another table. A
 * nucleus tag alone does not distinguish a table page from process DATA.
 * Each process link must have its reverse entry, including when the
 * proposed slot appears empty. Matching the count in both directions
 * excludes stale owners and requires at least one real incumbent.
 * Use this bounded DATA5 pass only for attachment or page reclamation.
 */
static uint8_t private_partial(struct table_page *group)
{
	uint8_t page = group->page, i, slot, occupied = 0, linked = 0;
	if (page < KOS_DAT_SRAM_FIRST ||
	    kos_page_owner[page - KOS_DAT_SRAM_FIRST] != KOS_PAGE_OWNER_NUCLEUS) return 0;
	for (i = 0; i < SR_TABLES_PER_PAGE; ++i)
		if (group->owners[i]) ++occupied;
	for (i = 0; i < SR_PROCESSES; ++i) {
		if (PROCESS(i).object_page != page) continue;
		slot = PROCESS(i).object_slot;
		if (slot >= SR_TABLES_PER_PAGE || group->owners[slot] != i + 1u) return 0;
		++linked;
	}
	return linked && linked == occupied;
}

/**
 * Attach one unused table to a validated pid. First ensure no live row
 * would be stranded by attachment. Fill partial pages before taking a
 * new one. Return a positive errno or zero. No mutation precedes consent
 * from the directory, reverse links and allocator.
 */
static uint8_t private_attach(uint8_t pid)
{
	struct table_page *empty = 0, *group;
	uint8_t i, slot;
	if (PROCESS(pid).object_slot) return KOS_EINVAL;
	for (i = 0; i < SR_APPLICATION_OBJECTS; ++i)
		if (private_objects.state[pid][i] & LOCAL_LIVE) return KOS_EINVAL;
	for (i = 0; i < SR_TABLE_PAGES; ++i) {
		group = &private_objects.groups[i];
		if (!group->page) {
			for (slot = 0; slot < SR_TABLES_PER_PAGE; ++slot)
				if (group->owners[slot]) return KOS_EINVAL;
			if (!empty) empty = group;
			continue;
		}
		for (slot = 0; slot < SR_TABLES_PER_PAGE; ++slot)
			if (!group->owners[slot]) {
				if (!private_partial(group)) return KOS_EINVAL;
				goto found;
			}
	}
	if (!empty || kos_pages_alloc(KOS_PAGE_PID_NUCLEUS, 1, &empty->page))
		return KOS_ENOSPC;
	group = empty;
	slot = 0;
found:
	group->owners[slot] = pid + 1u;
	PROCESS(pid).object_page = group->page;
	PROCESS(pid).object_slot = slot;
	return 0;
}

/**
 * Transfer a single object between caller stack and a live process table.
 * The manager serializes access. No pointer into metadata may be passed.
 * DATA5 stays home. IRQs retain the interrupted map and IFF is unchanged.
 *
 * 1. Calculate the local row offset and save the DATA6 predecessor.
 * 2. Borrow only the table aperture, then stage exactly one row.
 * 3. Restore the predecessor before accessing manager state again.
 */
static void private_transfer(uint8_t pid, uint8_t index, struct xmem_object *row,
			     uint8_t write)
{
	/* Phase 1. The largest byte offset is 7487, inside the table page. */
	uint8_t old = *(volatile uint8_t *)(KOS_DAT_SYSTEM + 6u);
	uint16_t offset = (uint16_t)PROCESS(pid).object_slot * SR_APPLICATION_OBJECTS + index;
	struct xmem_object *table;

	/* Phase 2. The transient pointer is meaningful only during this borrow. */
	kos_map_data6(PROCESS(pid).object_page);
	table = (struct xmem_object *)0xC000u + offset;
	if (write) *table = *row;
	else *row = *table;
	/* Phase 3. This writer has no refusal path. */
	kos_map_data6(old);
}

/**
 * Publish the caller's complete staged row and return a positive handle.
 * ENOSPC leaves the directory and stage unchanged. Payload ownership stays
 * with the caller on failure. Only the final store makes the slot live.
 */
int private_create(uint8_t pid, struct xmem_object *row)
{
	uint8_t *states;
	uint8_t index, generation;
	if (pid >= SR_PROCESSES || (PROCESS(pid).object_page && !private_group(pid)))
		return -KOS_EINVAL;
	if (!PROCESS(pid).object_page) {
		uint8_t error = private_attach(pid);
		if (error) return -error;
	}
	states = private_objects.state[pid];
	for (index = 0; index < SR_APPLICATION_OBJECTS; ++index)
		if (!(states[index] & LOCAL_LIVE)) break;
	if (index == SR_APPLICATION_OBJECTS) return -KOS_ENOSPC;
	generation = states[index] == SR_GEN_MASK ? 1u : states[index] + 1u;
	row->pid = pid;
	row->gen = generation;
	row->used = 1u;
	private_transfer(pid, index, row, 1u);
	private_objects.state[pid][index] = LOCAL_LIVE | generation;
	return ((uint16_t)index << 4) | generation;
}

/**
 * Resolve a complete local handle into stable stack storage. Reject malformed
 * or stale numbers before borrowing. The copied row must agree with the
 * selected directory entry and owner. A rejected output must be discarded.
 */
uint8_t private_lookup(uint8_t pid, uint16_t handle, struct xmem_object *row)
{
	uint8_t index = (uint8_t)(handle >> 4);
	uint8_t generation = handle & 15u;
	if (pid >= SR_PROCESSES || handle > XMEM_HANDLE_MAX || !generation ||
	    generation > SR_GEN_MASK || !private_group(pid) ||
	    private_objects.state[pid][index] != (LOCAL_LIVE | generation)) return 0;
	private_transfer(pid, index, row, 0u);
	return row->used && row->pid == pid && row->gen == generation;
}

/**
 * A sole directory owner is not proof that the backing can be freed.
 * Verify the reciprocal process links before a possible final return,
 * while refusal can still leave all payload and publication state intact.
 * On exit, all remaining rows will be removed as a single operation.
 */
static uint8_t private_retirable(uint8_t pid, uint8_t index)
{
	struct table_page *group;
	uint8_t i;
	if (index < SR_APPLICATION_OBJECTS) {
		for (i = 0; i < SR_APPLICATION_OBJECTS; ++i)
			if (i != index && (private_objects.state[pid][i] & LOCAL_LIVE)) return 1;
	}
	group = private_group(pid);
	if (!group) return 0;
	for (i = 0; i < SR_TABLES_PER_PAGE; ++i)
		if (i != PROCESS(pid).object_slot && group->owners[i]) return 1;
	return private_partial(group);
}

/**
 * Retire an admitted row after settling its views and physical ownership.
 * Preserve its generation. The last row drops the table, and only the last
 * occupied table returns the backing page to the global allocator.
 */
void private_forget(uint8_t pid, uint8_t index)
{
	uint8_t i;
	struct table_page *group = private_group(pid);
	if (!group) return;
	private_objects.state[pid][index] &= SR_GEN_MASK;
	for (i = 0; i < SR_APPLICATION_OBJECTS; ++i)
		if (private_objects.state[pid][i] & LOCAL_LIVE) return;
	group->owners[PROCESS(pid).object_slot] = 0;
	PROCESS(pid).object_page = PROCESS(pid).object_slot = 0;
	for (i = 0; i < SR_TABLES_PER_PAGE; ++i)
		if (group->owners[i]) return;
	kos_pages_free(KOS_PAGE_PID_NUCLEUS, &group->page, 1u);
	group->page = 0;
}

/**
 * Resolve liveness after pool bounds have been checked. Generations wrap
 * 1..7. Borrowed rows remain valid while their management data is mapped.
 */
static struct xmem_object *xmem_lookup_live(uint16_t handle)
{
	struct xmem_object *obj = &xmem_table[(uint8_t)(handle >> 4) - SR_APPLICATION_OBJECTS];

	if (obj->used == 0u || (uint8_t)(handle & 0x0Fu) != obj->gen) {
		return (struct xmem_object *)0;
	}
	return obj;
}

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
		if (xmem_table[index - SR_APPLICATION_OBJECTS].used == 0u) {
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
	struct xmem_object *obj = &xmem_table[index - SR_APPLICATION_OBJECTS];

	if (kos_pages_alloc(pid, count, obj->pages) != 0) {
		return -KOS_ENOSPC;
	}
	obj->gen = (uint8_t)(obj->gen + 1u);
	if (obj->gen >= XMEM_GENERATIONS) {
		obj->gen = 1u;
	}
	obj->pid = 0u;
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
	struct xmem_object *obj = &xmem_table[index - SR_APPLICATION_OBJECTS];

	uint8_t allocator_pid = KOS_PAGE_PID_NUCLEUS;
	kos_pages_free(allocator_pid, obj->pages, obj->count);
	obj->used = 0u;
}

/** Reserve payload first and roll it back on a refused table or local row. */
static int local_take(uint8_t pid, struct xmem_object *row)
{
	int handle;
	if (kos_pages_alloc(pid, row->count, row->pages)) return -KOS_ENOSPC;
	handle = private_create(pid, row);
	if (handle < 0) kos_pages_free(pid, row->pages, row->count);
	return handle;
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
	struct xmem_object row = {0};
	uint8_t pid = process_current_pid();
	int handle;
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
	/* Phase 3. Initialize the entire staged row before publication. */
	if (size > limit) {
		kos_syscall_error(KOS_ENOSPC);
		return;
	}
	row.count = count;
	row.requested = size;
	row.flags = (uint8_t)flags;
	row.type = KOS_XMEM_TYPE_RUNTIME;
	handle = local_take(pid, &row);
	if (handle < 0) kos_syscall_error(-handle);
	else kos_syscall_success(handle);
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
	struct xmem_object row = {0};
	int handle;
	uint8_t i;

	/* Phase 1: Validate loader metadata before selecting object slot. */
	if (pid >= PROCESS_TABLE_SIZE || id == 0u || id > EXE_MAX_SEGMENTS ||
	    size == 0u || zone > KOS_ZONES_MAX ||
	    (kind != EXE_SEG_KIND_DATA &&
	     (kind != EXE_SEG_KIND_CODE || zone == 0u))) {
		return -KOS_EINVAL;
	}
	/* Phase 2. Retain pages and local row as one transaction. */
	row.count = (size >> KOS_DAT_PAGE_SHIFT) + ((size & (KOS_DAT_PAGE_SIZE - 1u)) != 0);
	row.requested = size;
	row.type = KOS_XMEM_TYPE_SEGMENT;
	row.seg = XMEM_SEG(kind, id);
	row.zone = zone;
	handle = local_take(pid, &row);
	if (handle < 0) return handle;
	/* Phase 3. Return only the allocated page list in stable storage. */
	for (i = 0; i < row.count; ++i) pages[i] = row.pages[i];
	return 0;
}

/** Segment identity is meaningful only on a segment, never an SHM epoch. */
static struct xmem_object *xmem_segment_find(uint8_t pid, uint8_t id,
					     uint8_t *index, struct xmem_object *obj)
{
	uint8_t i;
	if (pid >= SR_PROCESSES) return 0;
	for (i = 0; i < XMEM_MAX_OBJECTS; ++i) {
		uint8_t state = private_objects.state[pid][i];
		if (!(state & LOCAL_LIVE)) continue;
		if (!private_lookup(pid, ((uint16_t)i << 4) | (state & SR_GEN_MASK), obj)) return 0;
		if (obj->type == KOS_XMEM_TYPE_SEGMENT && XMEM_SEG_ID(obj->seg) == id) {
			*index = i;
			return obj;
		}
	}
	return 0;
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

/* The exact predecessor may be a fixture page or another manager binding. */
#define LOCAL_VIEWS(pid) ((struct local_view *)((uint16_t)(0xC0u + (pid)) << 8))
#define DATA6_HOME() (*(volatile uint8_t *)(KOS_DAT_SYSTEM + 6u))

/**
 * Return first view whose low live generation is zero, or KOS_VIEW_MAX. No
 * reservation or mapping occurs; serialized caller owns publication.
 */
static uint8_t local_view_free(struct local_view *views, uint8_t index, uint8_t end)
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
static uint8_t local_view_gen(const struct local_view *view)
{
	uint8_t gen = (uint8_t)(((view->gen >> KOS_VIEW_LAST_SHIFT) &
				 KOS_VIEW_GEN_MASK) + 1u);

	return (gen > KOS_VIEW_GEN_MASK) ? 1u : gen;
}

static void local_view_publish(struct local_view *view, uint8_t zone,
			      uint8_t object, uint8_t entry, uint8_t count,
			      uint8_t gen)
{
	view->zone = zone;
	view->below = 0u;
	view->object = object;
	view->entry = entry;
	view->count = count;
	view->gen = gen;
}

static void local_view_invalidate(struct local_view *view)
{
	view->gen = (uint8_t)((view->gen & KOS_VIEW_GEN_MASK) << KOS_VIEW_LAST_SHIFT);
}

/**
 * Resolve owned CODE segment, validate declared CODE zone/width and obtain
 * free view. Build zone-width pages from segment followed by home backing;
 * reserve a closed generation and return view id. Return
 * -EINVAL/-ENOSPC before publication on refusal. The live generation excludes
 * reuse until commit marks it OPEN|CODE or process teardown clears it.
 *
 * Implementation walkthrough:
 * 1. Resolve owned CODE segment and validate bound zone before selecting a free
 * view.
 * 2. Refuse table exhaustion before any live descriptor publication.
 * 3. Fill full-zone backing, then reserve the closed descriptor and
 * generation
 * id.
 */
int kos_xmem_code_view(uint8_t pid, uint8_t id)
{
	struct xmem_object row, *obj;
	struct local_view *view;
	uint8_t old = DATA6_HOME();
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
		? xmem_segment_find(pid, id, &object, &row)
		: (struct xmem_object *)0;
	if (obj == (struct xmem_object *)0 ||
	    XMEM_SEG_KIND(obj->seg) != EXE_SEG_KIND_CODE ||
	    obj->zone == 0u || obj->zone > KOS_ZONES_MAX) {
		return -KOS_EINVAL;
	}
	plan = PROCESS(pid).plan[obj->zone - 1u];
	first = EXE_ZONE_FIRST(plan);
	width = EXE_ZONE_COUNT(plan);
	if (EXE_ZONE_USE(plan) != EXE_ZONE_USE_CODE || obj->count > width) {
		return -KOS_EINVAL;
	}
	/* Phase 2: Refuse table exhaustion before any live descriptor publication. */
	kos_map_data6(kos_view_page);
	index = local_view_free(LOCAL_VIEWS(pid), 0u, KOS_VIEW_MAX);
	if (index == KOS_VIEW_MAX) {
		kos_map_data6(old);
		return -KOS_ENOSPC;
	}
	/* Phase 3: Fill full-zone backing, then reserve the closed descriptor and
	 * generation id.
	 */
	view = &LOCAL_VIEWS(pid)[index];
	own = &PROCESS(pid).home[first];
	for (i = 0u; i < width; ++i) {
		view->pages[i] = (i < obj->count) ? obj->pages[i] : own[i];
	}
	gen = local_view_gen(view);
	local_view_publish(view, obj->zone, object,
			  (uint8_t)(KOS_DAT_ENTRIES + first), width,
			  gen);
	kos_map_data6(old);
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

/* Compact links are local indices and nonzero generations. A retained
 * page belongs to a publication slot, independent of any local row. */
#define SHM_ALIAS KOS_XMEM_TYPE_SHARED
#define SHM_BOUND 2u
#define SHM_LINK(i, g) ((uint8_t)(((i) << 3) | (g)))
#define SHM_TAG(i) ((uint8_t)(SR_LIFECYCLE_TAG_FIRST + (i)))
#define SHM_HANDLE(link) (((uint16_t)((link) >> 3) << 4) | ((link) & SR_GEN_MASK))
struct publication shm_names[SR_PUBLICATIONS];
uint8_t shm_links[SR_PROCESSES][SR_PUBLICATIONS];
_Static_assert(SHM_TAG(SR_PUBLICATIONS - 1u) == SR_LIFECYCLE_TAG_LAST &&
	       SR_PROCESSES * 255u < 65535u, "publication identity and reference capacity");

/** Check page ownership and uniqueness before freeing a private list. */
static uint8_t local_pages(const struct xmem_object *row)
{
	uint8_t i, j;
	if (!row->count || row->count > XMEM_MAX_PAGES) return 0;
	for (i = 0; i < row->count; ++i) {
		uint8_t p = row->pages[i];
		if (p < KOS_DAT_SRAM_FIRST || kos_page_owner[p - KOS_DAT_SRAM_FIRST] != row->pid + 1u)
			return 0;
		for (j = 0; j < i; ++j) if (row->pages[j] == p) return 0;
	}
	return 1;
}

/** Resolve a prepared or acquired row without consulting another local
 * table. A compact link is meaningful only under this pid and epoch. */
static struct xmem_object *xmem_lookup(uint16_t handle, uint8_t pid, struct xmem_object *row)
{
	struct publication *pub;
	uint8_t slot, link;
	if (!private_lookup(pid, handle, row)) return 0;
	if (row->used == 1u && (row->type == KOS_XMEM_TYPE_SEGMENT ||
	    (row->type == KOS_XMEM_TYPE_RUNTIME && !row->zone && !row->seg)))
		return row;
	slot = row->zone - 1u;
	if (slot >= SR_PUBLICATIONS || row->requested != KOS_DAT_PAGE_SIZE ||
	    row->count != 1u || row->flags) return 0;
	pub = &shm_names[slot];
	if (!pub->epoch || row->seg != pub->epoch || row->pages[0] != pub->page ||
	    pub->page < KOS_DAT_SRAM_FIRST ||
	    kos_page_owner[pub->page - KOS_DAT_SRAM_FIRST] != SHM_TAG(slot)) return 0;
	link = SHM_LINK(handle >> 4, row->gen);
	if (row->type == SHM_ALIAS && row->used == 1u && shm_links[pid][slot] == link &&
	    PROCESS(pid).refs[slot] && PROCESS(pid).refs[slot] <= pub->total) return row;
	if (row->type == KOS_XMEM_TYPE_RUNTIME && row->used == SHM_BOUND &&
	    pub->source == link && pub->owner == pid + 1u) return row;
	return 0;
}

/** Check the source before any registry transition. The single stage
 * contains the bound row on successful return with a live source. */
static uint8_t shm_source(uint8_t slot, struct xmem_object *row)
{
	struct publication *pub = &shm_names[slot];
	if (!pub->owner) return !pub->source && !pub->key[0] && pub->total && pub->epoch &&
		pub->page >= KOS_DAT_SRAM_FIRST &&
		kos_page_owner[pub->page - KOS_DAT_SRAM_FIRST] == SHM_TAG(slot);
	return (pub->key[0] || pub->total) &&
		xmem_lookup(SHM_HANDLE(pub->source), pub->owner - 1u, row) &&
		row->used == SHM_BOUND && row->zone == slot + 1u;
}

/** Require an exact local count/link pair and reciprocal row on acquisition. */
static uint8_t shm_local(uint8_t pid, uint8_t slot, struct xmem_object *row)
{
	uint8_t link = shm_links[pid][slot];
	if (!PROCESS(pid).refs[slot]) return !link;
	return xmem_lookup(SHM_HANDLE(link), pid, row) && row->type == SHM_ALIAS &&
		row->zone == slot + 1u;
}

/** Before recycling backing, no other pid may still have either half of
 * an acquisition. For a vacant slot pass an out-of-range exemption. */
static uint8_t shm_drained(uint8_t slot, uint8_t except)
{
	uint8_t pid;
	for (pid = 0; pid < SR_PROCESSES; ++pid)
		if (pid != except && (PROCESS(pid).refs[slot] || shm_links[pid][slot])) return 0;
	return 1;
}

/** Probe pins or invalidate closed descriptors on just this process slice. */
static uint8_t local_views_drop(uint8_t pid, uint8_t index, uint8_t commit)
{
	uint8_t old = DATA6_HOME(), i, busy = 0;
	struct local_view *view = LOCAL_VIEWS(pid);
	kos_map_data6(kos_view_page);
	for (i = 0; i < KOS_VIEW_MAX; ++i, ++view) {
		if (!(view->gen & KOS_VIEW_GEN_MASK) || view->object != index) continue;
		if (commit) local_view_invalidate(view);
		else if (view->gen & KOS_VIEW_OPEN) { busy = 1; break; }
	}
	kos_map_data6(old);
	return busy;
}

/**
 * Drop a publisher, withdraw a key or release acquisitions. All fallible
 * checks precede the allocator exchange. A departing source is retired by
 * its caller. A surviving source regains private custody only after drain.
 * The source stage is never shared with a transient DATA6 pointer.
 */
enum { SHM_WITHDRAW, SHM_DROP, SHM_RELEASE, SHM_EXIT };
static uint8_t shm_change(uint8_t slot, uint8_t pid, uint8_t op, struct xmem_object *row)
{
	struct publication *pub = &shm_names[slot];
	uint8_t n = PROCESS(pid).refs[slot], owner = pub->owner, named = pub->key[0];
	uint8_t drop = op == SHM_DROP || (op == SHM_EXIT && owner == pid + 1u);
	uint8_t remove = op == SHM_RELEASE ? 1u : op == SHM_EXIT ? n : 0u;
	uint8_t tag = SHM_TAG(slot);
	uint16_t total;

	/* Phase 1. Check local and source links before computing custody. */
	if (!shm_local(pid, slot, row) || !shm_source(slot, row) || remove > n || n > pub->total)
		return KOS_EINVAL;
	if (drop) owner = 0;
	if (drop || op == SHM_WITHDRAW) named = 0;
	total = pub->total - remove;
	if (!total && (remove != n || !shm_drained(slot, pid))) return KOS_EINVAL;

	/* Phase 2. shm_source checked the page, its exact tag and any
	 * surviving owner. The serialized manager keeps those facts stable
	 * through invalidation. Exit already discarded the departing slice. */
	if (op == SHM_DROP) local_views_drop(pid, pub->source >> 3, 1u);
	if (op == SHM_RELEASE && remove == n)
		local_views_drop(pid, shm_links[pid][slot] >> 3, 1u);
	if (!named && !total) kos_pages_exchange(pub->page, tag, owner);
	if (remove) {
		PROCESS(pid).refs[slot] -= remove;
		if (remove == n) {
			uint8_t index = shm_links[pid][slot] >> 3;
			shm_links[pid][slot] = 0;
			private_forget(pid, index);
		}
	}
	pub->total = total;
	if (!named) __builtin_memset(pub->key, 0, sizeof(pub->key));
	if (drop) pub->source = pub->owner = 0;
	if (!named && !total) {
		if (owner) {
			row->used = 1u;
			row->seg = row->zone = 0;
			private_transfer(owner - 1u, pub->source >> 3, row, 1u);
		}
		pub->source = pub->owner = pub->page = 0;
	}
	return 0;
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
 * 3. Exchange custody and record the page directly in a vacant publication.
 * No payload bytes are read, initialized or copied by publication.
 */
void kos_shm_named(uint16_t block)
{
	const struct kos_xmem_name_args *args = (const struct kos_xmem_name_args *)block;
	struct xmem_object row;
	struct publication *pub;
	uint8_t pid = process_current_pid(), i, slot, op, empty = SR_PUBLICATIONS;
	int handle;
	if (pid >= SR_PROCESSES || !kos_syscall_block_ok(block, sizeof(*args))) goto invalid;
	if (*kos_view_handler) goto busy;
	op = args->op;
	if (op < KOS_XMEM_NAME_PUBLISH || op > KOS_XMEM_NAME_WITHDRAW ||
	    args->reserved || !shm_key(args->name)) goto invalid;
	if (op != KOS_XMEM_NAME_OPEN) {
		if (!xmem_lookup(args->source, pid, &row) || row.type != KOS_XMEM_TYPE_RUNTIME ||
		    row.requested != KOS_DAT_PAGE_SIZE || row.count != 1u || row.flags) goto invalid;
	} else if (args->source) goto invalid;

	/* Find a live name, remembering the first wholly vacant record. */
	for (slot = 0; slot < SR_PUBLICATIONS; ++slot) {
		pub = &shm_names[slot];
		if (!pub->page) {
			if (pub->owner || pub->source || pub->key[0] || pub->total) goto invalid;
			if (empty == SR_PUBLICATIONS) empty = slot;
			continue;
		}
		for (i = 0; i < 8u && pub->key[i] == kos_user_copy_staging[i]; ++i) {}
		if (i == 8u) break;
	}
	if (slot < SR_PUBLICATIONS) {
		if (op == KOS_XMEM_NAME_PUBLISH) {
			kos_syscall_error(KOS_EEXIST);
			return;
		}
		if (op == KOS_XMEM_NAME_WITHDRAW) {
			if (row.zone != slot + 1u || row.used != SHM_BOUND ||
			    shm_change(slot, pid, SHM_WITHDRAW, &row)) goto invalid;
			goto done;
		}
		if (!shm_source(slot, &row) || !shm_local(pid, slot, &row)) goto invalid;
		if (PROCESS(pid).refs[slot] == 255u) goto full;
		if (PROCESS(pid).refs[slot]) {
			handle = SHM_HANDLE(shm_links[pid][slot]);
		} else {
			/* Reserve the row before publishing a count or compact link. */
			__builtin_memset(&row, 0, sizeof(row));
			row.type = SHM_ALIAS;
			row.requested = KOS_DAT_PAGE_SIZE;
			row.count = 1u;
			row.pages[0] = pub->page;
			row.zone = slot + 1u;
			row.seg = pub->epoch;
			handle = private_create(pid, &row);
			if (handle < 0) {
				kos_syscall_error(-handle);
				return;
			}
			shm_links[pid][slot] = SHM_LINK(handle >> 4, row.gen);
		}
		++PROCESS(pid).refs[slot];
		++pub->total;
		kos_syscall_success(handle);
		return;
	}
	if (op != KOS_XMEM_NAME_PUBLISH) {
		kos_syscall_error(KOS_ENOENT);
		return;
	}
	if (row.zone || row.used != 1u) goto busy;
	if (empty == SR_PUBLICATIONS) goto full;
	slot = empty;
	pub = &shm_names[slot];
	if (!shm_drained(slot, SR_PROCESSES) ||
	    !kos_pages_exchange(row.pages[0], pid + 1u, SHM_TAG(slot))) goto invalid;
	pub->page = row.pages[0];
	pub->owner = pid + 1u;
	pub->source = SHM_LINK(args->source >> 4, row.gen);
	if (!++pub->epoch) ++pub->epoch;
	row.zone = slot + 1u;
	row.used = SHM_BOUND;
	row.seg = pub->epoch;
	private_transfer(pid, args->source >> 4, &row, 1u);
	for (i = 0; i < 8u; ++i) pub->key[i] = kos_user_copy_staging[i];
done:
	kos_syscall_success(0);
	return;
full:
	kos_syscall_error(KOS_ENOSPC);
	return;
busy:
	kos_syscall_error(KOS_EBUSY);
	return;
invalid:
	kos_syscall_error(KOS_EINVAL);
}

/** Release one acquisition or retire a private runtime object. Pins matter
 * only on the last local release. Refusals leave all ownership intact. */
void kos_xmem_free(uint16_t block)
{
	struct kos_xmem_free_args *args = (struct kos_xmem_free_args *)block;
	struct xmem_object row;
	uint8_t pid = process_current_pid(), index, slot;
	if (!kos_syscall_block_ok(block, sizeof(*args)) ||
	    !xmem_lookup(args->handle, pid, &row) || row.type == KOS_XMEM_TYPE_SEGMENT) goto invalid;
	index = args->handle >> 4;
	slot = row.zone - 1u;
	if (row.type != SHM_ALIAS || PROCESS(pid).refs[slot] == 1u) {
		if (local_views_drop(pid, index, 0)) {
			kos_syscall_error(KOS_EBUSY);
			return;
		}
		if (!private_retirable(pid, index)) goto invalid;
	}
	if (row.type == SHM_ALIAS) {
		if (shm_change(slot, pid, SHM_RELEASE, &row)) goto invalid;
	} else {
		if (row.used == SHM_BOUND) {
			if (shm_change(slot, pid, SHM_DROP, &row)) goto invalid;
		} else {
			if (!local_pages(&row)) goto invalid;
			local_views_drop(pid, index, 1u);
			kos_pages_free(pid, row.pages, row.count);
		}
		private_forget(pid, index);
	}
	kos_syscall_success(0);
	return;
invalid:
	kos_syscall_error(KOS_EINVAL);
}

/** Copy through the stable staged row while both data windows may move. */
static void xmem_transfer(uint16_t block, uint8_t to_caller)
{
	struct kos_xmem_io_args *args = (struct kos_xmem_io_args *)block;
	struct xmem_object row, *obj;
	uint16_t within;
	uint16_t buffer;
	uint16_t length;
	uint8_t page;
	uint8_t left;
	const uint8_t *pages;

	/* Phase 1: Validate request and owned handle, preserving zero-length buffer
	 * exception.
	 */
	if (!kos_syscall_block_ok(block, sizeof(*args)) ||
	    args->reserved != 0u) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	obj = xmem_lookup(args->handle, process_current_pid(), &row);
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
	pages = obj->pages + page;

	if (to_caller != 0u) {
		kos_driver_copy(pages, within, kos_caller_map(),
			       buffer, length);
	} else {
		kos_driver_copy(kos_caller_map(), buffer, pages,
			       within, length);
	}
	kos_syscall_success(length);
}

#if defined(__SDCC)
/* Independent of the generated declarations, pin the offsets and constants
 * used by the SDCC page-read helper below. */
#define XIO_AT(field, n) (__builtin_offsetof(struct kos_xmem_io_args, field) == (n))
#define XROW_AT(field, n) (__builtin_offsetof(struct xmem_object, field) == (n))
_Static_assert(sizeof(struct kos_xmem_io_args) == 10 && XIO_AT(handle, 0) &&
	       XIO_AT(offset, 2) && XIO_AT(buffer, 4) && XIO_AT(length, 6) &&
	       XIO_AT(offset_high, 8) && XIO_AT(reserved, 9), "read argument layout");
_Static_assert(XROW_AT(used, 0) && XROW_AT(pid, 1) && XROW_AT(gen, 2) &&
	       XROW_AT(count, 3) && XROW_AT(type, 5) && XROW_AT(pages, 8) &&
	       XROW_AT(seg, 24) && XROW_AT(zone, 25) && SR_OBJECT_SIZE == 26 &&
	       KOS_XMEM_TYPE_RUNTIME == 1, "read row layout");
#undef XIO_AT
#undef XROW_AT
_Static_assert(SR_PROCESSES == 32 && sizeof(struct process) == 256 &&
	       __builtin_offsetof(struct process, object_page) == 253 &&
	       __builtin_offsetof(struct process, object_slot) == 254 &&
	       __builtin_offsetof(struct table_page, page) == 0 &&
	       __builtin_offsetof(struct table_page, owners) == 1 &&
	       SR_APPLICATION_OBJECTS == 32 && SR_GEN_MASK == 7 && LOCAL_LIVE == 128 &&
	       SR_TABLES_PER_PAGE == 9 && SR_TABLE_PAGES == 4 && TABLE_SIZE == 10 &&
	       __builtin_offsetof(struct private_directory, state) == 40,
	       "read table geometry");
_Static_assert(KOS_DAT_SYSTEM + 6 == 0xef16 && KOS_DAT_SRAM_FIRST == 128 &&
	       KOS_PAGE_OWNER_NUCLEUS == 128 && KOS_DAT_PAGE_SIZE == 8192,
	       "read aperture and allocator");

/**
 * Read a nonempty range in one 8 KiB page of an ordinary runtime object.
 * A miss leaves the request unchanged for the general transfer. The common
 * path handles shared objects, segments, offsets >= 64 KiB, page crossings,
 * zero lengths and all refusals. No manager pointer crosses a DATA6 loan.
 * HL takes the block, A returns one on completion or zero for fallback.
 * IX and SP are restored, AF/BC/DE/HL and IY may change. Neither the helper
 * nor its mapper writes IFF. Both post-borrow exits restore the exact
 * predecessor before any manager access or driver copy.
 */
static uint8_t read_local_page(uint16_t block) __naked
{
	block;
	__asm
	; IX keeps the checked argument block. Fail before any copy.
	push ix
	push hl
	ld de,#10
	call _kos_syscall_block_ok
	pop ix
	or a
	jp z,00910$
	ld a,9(ix)
	or 8(ix)
	jp nz,00910$
	ld e,6(ix)
	ld d,7(ix)
	ld a,e
	or d
	jp z,00910$
	ld l,2(ix)
	ld a,3(ix)
	and #31
	ld h,a
	add hl,de
	jp c,00910$
	dec hl
	ld a,h
	cp #32
	jp nc,00910$
	ld l,4(ix)
	ld h,5(ix)
	call _kos_syscall_buffer_ok
	or a
	jp z,00910$

	; C = PID, B = row. Validate the full handle and manager history.
	call _process_current_pid
	cp #32
	jp nc,00910$
	ld c,a
	ld a,1(ix)
	cp #2
	jp nc,00910$
	rrca
	ld a,0(ix)
	rra
	rrca
	rrca
	rrca
	and #31
	ld b,a
	ld l,c
	ld h,#0
	add hl,hl
	add hl,hl
	add hl,hl
	add hl,hl
	add hl,hl
	ld e,b
	ld d,#0
	add hl,de
	ld de,#(_private_objects+40)
	add hl,de
	ld a,0(ix)
	and #15
	dec a
	cp #7
	jp nc,00910$
	add a,#0x81
	cp (hl)
	jp nz,00910$

	; Require nucleus backing and a reciprocal manager directory link.
	ld a,c
	add a,#0xa0
	ld h,a
	ld l,#253
	ld a,(hl)
	or a
	jp p,00910$
	ld e,a
	inc l
	ld a,(hl)
	cp #9
	jp nc,00910$
	ld d,#0
	ld hl,#_kos_page_owner
	res 7,e
	add hl,de
	set 7,e
	ld d,e
	ld e,a
	ld a,(hl)
	cp #128
	jp nz,00910$
	push bc
	ld hl,#_private_objects
	ld bc,#10
	ld a,d
	cp (hl)
	jr z,00901$
	add hl,bc
	cp (hl)
	jr z,00901$
	add hl,bc
	cp (hl)
	jr z,00901$
	add hl,bc
	cp (hl)
00901$:
	pop bc
	jp nz,00910$
	inc hl
	ld a,d
	ld d,#0
	add hl,de
	ld a,(hl)
	dec a
	cp c
	jp nz,00910$
	; Compute C000h + 26 * (slot * 32 + index) before the loan.
	ld a,(#0xef16)
	push af
	push bc
	ld a,c
	add a,#0xa0
	ld h,a
	ld l,#253
	ld a,(hl)
	ld l,e
	ld h,d
	add hl,hl
	add hl,hl
	add hl,hl
	add hl,hl
	add hl,hl
	ld e,b
	add hl,de
	add hl,hl
	ld e,l
	ld d,h
	add hl,hl
	add hl,de
	add hl,hl
	add hl,hl
	add hl,de
	set 7,h
	set 6,h
	push hl
	call _kos_map_data6
	pop hl
	pop bc
	; Exactly one private runtime row, matching PID, generation and range.
	ld a,(hl)
	dec a
	jr nz,00909$
	inc hl
	ld a,c
	cp (hl)
	jr nz,00909$
	inc hl
	ld a,0(ix)
	and #15
	cp (hl)
	jr nz,00909$
	inc hl
	ld a,(hl)
	cp #17
	jr nc,00909$
	ld a,3(ix)
	rlca
	rlca
	rlca
	and #7
	cp (hl)
	jr nc,00909$
	ld e,a
	inc hl
	inc hl
	ld a,(hl)
	dec a
	jr nz,00909$
	ld bc,#19
	add hl,bc
	ld a,(hl)
	inc hl
	or (hl)
	jr nz,00909$
	ld d,#0
	add hl,de
	ld de,#-17
	add hl,de
	ld c,(hl)
	; Stage only the selected page on stable stack storage.
	pop af
	push bc
	call _kos_map_data6
	ld hl,#0
	add hl,sp
	ld e,6(ix)
	ld d,7(ix)
	push de
	push de
	ld e,4(ix)
	ld d,5(ix)
	push de
	ld de,(_kos_gate_saved_image)
	push de
	ld e,2(ix)
	ld a,3(ix)
	and #31
	ld d,a
	call _kos_driver_copy
	pop hl
	pop bc
	call _kos_syscall_success
	ld a,#1
	pop ix
	ret
00909$:
	pop af
	call _kos_map_data6
00910$:
	xor a
	pop ix
	ret
	__endasm;
}
#endif

/**
 * Invoke shared transfer with object as source and caller map as destination.
 * Shared implementation owns validation, copy-window effects and result
 * publication.
 */
void kos_xmem_read(uint16_t block)
{
#if defined(__SDCC)
	if (read_local_page(block)) return;
#endif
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
	struct xmem_object row, *obj;
	uint8_t record[8];
	uint16_t allocated;

	if (!kos_syscall_block_ok(block, sizeof(*args)) ||
	    !kos_syscall_buffer_ok(args->buffer,
				   (uint16_t)sizeof(struct kos_xmem_info))) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	obj = xmem_lookup(args->handle, process_current_pid(), &row);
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
	struct xmem_object row, *obj;
	struct local_view *view;
	uint8_t old = DATA6_HOME();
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
	obj = xmem_segment_find(pid, args->segment, &index, &row);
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
		? (uint8_t)(EXE_ZONE_FIRST(PROCESS(pid)
						   .plan[obj->zone - 1u]) << 5)
		: 0u;
	record[10] = 0u;
	record[11] = 0u;
	/* Phase 3: Find the segment pinned CODE view without activating it. */
	kos_map_data6(kos_view_page);
	view = LOCAL_VIEWS(pid);
	for (i = 0u; i < KOS_VIEW_MAX; ++i, ++view) {
		if ((view->gen & KOS_VIEW_GEN_MASK) != 0u &&
		    (view->gen & KOS_VIEW_CODE) != 0u &&
		    view->object == index) {
			record[7] = (uint8_t)((uint8_t)(i << 3) |
					      (view->gen & KOS_VIEW_GEN_MASK));
		}
	}
	/* Phase 4: Copy stable stack record to caller map and publish success. */
	kos_map_data6(old);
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
	struct xmem_object row, *obj;
	struct local_view *view;
	uint8_t old = DATA6_HOME();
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
	obj = xmem_lookup(args->handle, pid, &row);
	plan = (zone < KOS_ZONES_MAX) ? PROCESS(pid).plan[zone] : 0u;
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
	kos_map_data6(kos_view_page);
	index = local_view_free(LOCAL_VIEWS(pid), 0u, KOS_VIEW_MAX);
	if (index == KOS_VIEW_MAX) {
		kos_map_data6(old);
		kos_syscall_error(KOS_ENOSPC);
		return;
	}
	/* Phase 3: Fill zone-width page references, padding beyond object remainder with
	 * home backing.
	 */
	view = &LOCAL_VIEWS(pid)[index];
	first = EXE_ZONE_FIRST(plan);
	width = EXE_ZONE_COUNT(plan);
	within &= KOS_DAT_PAGE_SIZE - 1u;
	left = (uint8_t)(obj->count - page);
	own = &PROCESS(pid).home[first];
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
	gen = local_view_gen(view);
	local_view_publish(view, (uint8_t)(zone + 1u),
			  (uint8_t)(args->handle >> 4),
			  (uint8_t)(KOS_DAT_ENTRIES + first), width, gen);
	kos_map_data6(old);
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
	struct local_view *view;
	uint8_t old = DATA6_HOME(), pid = process_current_pid();
	uint8_t id;

	if (!kos_syscall_block_ok(block, sizeof(*args)) ||
	    pid >= SR_PROCESSES || args->reserved != 0u) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	id = args->view;
	kos_map_data6(kos_view_page);
	view = &LOCAL_VIEWS(pid)[(id >> 3) & (KOS_VIEW_MAX - 1u)];
	if ((id & KOS_VIEW_GEN_MASK) == 0u || id >= (KOS_VIEW_MAX << 3) ||
	    (view->gen & KOS_VIEW_GEN_MASK) != (id & KOS_VIEW_GEN_MASK)) {
		kos_map_data6(old);
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	if ((view->gen & KOS_VIEW_OPEN) != 0u) {
		kos_map_data6(old);
		kos_syscall_error(KOS_EBUSY);
		return;
	}
	local_view_invalidate(view);
	kos_map_data6(old);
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
 * Abandon the departing mapping after checking all shared and private
 * custody. Invalidate views and activations before settling pages.
 * The caller handles provider cleanup and abandons the working map.
 * A refusal must reach panic before the PID sweep or slot reuse.
 */
int kos_xmem_release_process(uint8_t pid)
{
	struct xmem_object row;
	uint8_t index, state;
	struct publication *pub;

	if (PROCESS(pid).object_page && !private_retirable(pid, SR_APPLICATION_OBJECTS))
		return -KOS_EINVAL;
	/* Preflight global custody, including unrelated orphans, before a PID
	 * sweep could accidentally free their retained page. Verify both local
	 * links and every row we are about to settle before changing counts. */
	for (index = 0; index < SR_PUBLICATIONS; ++index) {
		pub = &shm_names[index];
		if (!pub->page) {
			if (pub->owner || pub->source || pub->total || pub->key[0] ||
			    PROCESS(pid).refs[index] || shm_links[pid][index]) return -KOS_EINVAL;
			continue;
		}
		if (!shm_source(index, &row) || !shm_local(pid, index, &row) ||
		    (pub->total == PROCESS(pid).refs[index] && !shm_drained(index, pid)))
			return -KOS_EINVAL;
	}
	for (index = 0; index < XMEM_MAX_OBJECTS; ++index) {
		state = private_objects.state[pid][index];
		if (!(state & LOCAL_LIVE)) continue;
		if (!xmem_lookup(((uint16_t)index << 4) | (state & SR_GEN_MASK), pid, &row))
			return -KOS_EINVAL;
		if (row.used == 1u && row.type != SHM_ALIAS && !local_pages(&row)) return -KOS_EINVAL;
	}
	/* No manager refusal may invalidate a live descriptor or activation. */
	kos_view_release_process(pid);
	/* An exiting publisher can also hold its own acquisition. Retire
	 * the acquisition inside the transition, then its source below. */
	for (index = 0; index < SR_PUBLICATIONS; ++index) {
		if ((shm_names[index].owner == pid + 1u || PROCESS(pid).refs[index]) &&
		    shm_change(index, pid, SHM_EXIT, &row)) return -KOS_EINVAL;
	}
	for (index = 0; index < XMEM_MAX_OBJECTS; ++index) {
		if (!(private_objects.state[pid][index] & LOCAL_LIVE)) continue;
		private_transfer(pid, index, &row, 0);
		if (row.used != SHM_BOUND) kos_pages_free(pid, row.pages, row.count);
		private_forget(pid, index);
	}
	return 0;
}

/** Clear the process's mapped slice retaining both generation histories. */
void kos_view_release_process(uint8_t pid)
{
	uint8_t old = DATA6_HOME();
	struct local_view *view = LOCAL_VIEWS(pid);
	uint8_t i;

	/* Phase 1: Invalidate pid CODE activation records before discarding view
	 * references.
	 */
	kos_map_data6(kos_view_page);
	kos_act_release_process(pid);
	/* Phase 2: Invalidate each owned descriptor while retaining last-generation bits. */
	for (i = 0u; i < KOS_VIEW_MAX; ++i, ++view) {
		if ((view->gen & KOS_VIEW_GEN_MASK) != 0u) {
			view->gen = (uint8_t)((view->gen & KOS_VIEW_GEN_MASK) <<
					      KOS_VIEW_LAST_SHIFT);
		}
	}
	/* Phase 3: Clear zone plan/tops after descriptors; lifecycle separately abandons
	 * maps and frees objects.
	 */
	kos_map_data6(old);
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
	uint8_t old = DATA6_HOME();
	uint8_t *top = PROCESS(pid).top;
	uint8_t zone;

	/* Phase 1: Inspect each current-pid zone top while interrupted foreground is
	 * suspended.
	 */
	kos_map_data6(kos_view_page);
	for (zone = 0u; zone < KOS_ZONES_MAX; ++zone) {
		struct local_view *view = (struct local_view *)0;
		uint8_t id = top[zone];

		/* Phase 2: Strip contiguous handler DATA views; stop before foreground view or
		 * CODE activation.
		 */
		while (id != 0u && id < KOS_ACT_COOKIE) {
			struct local_view *open = &LOCAL_VIEWS(pid)[id >> 3];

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
		if (view == (struct local_view *)0) {
			continue;
		}
		top[zone] = id;
		kos_caller_patch(view->entry, view->count,
				 (id != 0u) ? LOCAL_VIEWS(pid)[id >> 3].pages
					    : kos_dat_running + (view->entry -
								 KOS_DAT_ENTRIES));
	}
	/* Phase 4: Retarget home pointers after all zone stack heads and saved mappings
	 * agree.
	 */
	kos_map_data6(old);
	kos_view_home();
}

/**
 * Return physical SRAM page for live owned handle and in-range object page;
 * otherwise zero sentinel. Bound sources and acquisitions are never eligible
 * for takeover. Borrowed value remains valid only while object
 * survives. Used to validate personality list before abandoning object
 * ownership; no DAT write.
 */
uint8_t kos_xmem_page(uint16_t handle, uint8_t page, uint8_t pid)
{
	struct xmem_object row, *obj = xmem_lookup(handle, pid, &row);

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
	struct xmem_object *obj = &xmem_table[object - SR_APPLICATION_OBJECTS];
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
	const struct xmem_object *obj = &xmem_table[index - SR_APPLICATION_OBJECTS];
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
	xmem_table[index - SR_APPLICATION_OBJECTS].type = KOS_XMEM_TYPE_RUNTIME;
	xmem_table[index - SR_APPLICATION_OBJECTS].flags = 0u;
	for (i = 0u; i < count; ++i) {
		dst[i] = xmem_table[index - SR_APPLICATION_OBJECTS].pages[i];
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
	kos_xmem_system_publish(req->owner, ((uint16_t)index << 4) | xmem_table[index - SR_APPLICATION_OBJECTS].gen);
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
	if (req->op == KOS_XMEM_MANAGER_SEGMENT_ALLOC) {
		/* Reserve each segment and its CODE row together. The caller
		 * tears down all earlier reservations on either refusal. */
		rc = kos_xmem_segment_alloc(req->view, (uint8_t)req->expected,
			(uint8_t)(req->offset >> 8), (uint8_t)req->offset, req->size, req->buffer);
		if (rc) return EXE_EXEC_ERR_NOSPACE;
		if ((req->offset >> 8) != EXE_SEG_KIND_CODE) return 0;
		rc = kos_xmem_code_view(req->view, (uint8_t)req->expected);
		return rc < 0 ? rc : 0;
	}
	if (req->op == KOS_XMEM_MANAGER_CODE_COMMIT) {
		/* No program code has run yet. All live descriptors of this
		 * owner are reserved CODE segments. No allocation or activation. */
		uint8_t old = DATA6_HOME();
		struct local_view *local;
		if (req->view >= SR_PROCESSES) return -KOS_EINVAL;
		kos_map_data6(kos_view_page);
		local = LOCAL_VIEWS(req->view);
		for (i = 0; i < KOS_VIEW_MAX; ++i, ++local)
			if (local->gen & KOS_VIEW_GEN_MASK) local->gen |= KOS_VIEW_OPEN | KOS_VIEW_CODE;
		kos_map_data6(old);
		return 0;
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
	/* Retirement validates every publication and local object, then
	 * drains them with one staged row. Keep that path outside the
	 * native read/replace frame so the fixed gate budget still holds. */
	if (req->op == KOS_XMEM_MANAGER_PROCESS_RELEASE) {
		if (req->view >= PROCESS_TABLE_SIZE) {
			return -KOS_EINVAL;
		}
		return kos_xmem_release_process(req->view);
	}
	return system_manage(req);
}
