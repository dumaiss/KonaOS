/* KonaOS Mk2 fixed-core IPC substrate (architecture 4.9).
 *
 * Endpoint/bootstrap tables, descriptors and callback state remain visible
 * while system entries 3-6 show the resident driver domain. Nested driver
 * calls stay in that domain; nucleus endpoints restore their own cold set.
 * Descriptor and bulk copies resolve both page lists through the copy
 * windows using kos_driver_copy on its own stack, then restore the domain.
 * Page-zero bulk spans and caller borrowing preserve their ownership,
 * overlap and lifetime checks. The IRQ trampoline saves and restores the
 * interrupted domain entries while the nucleus owns vectoring and stacks.
 * The cold driver loader allocates domain pages and invokes boot/init
 * through ipc_driver_run. Calls are serialized by the syscall/IRQ gates. */

#include "kos/ipc.h"
#include "kos/syscall.h"
#include "kos/errno.h"
#include "irq_types.h"
#include "kernel.h"
#include "platform.h"
#include "process.h"

#include "kernel/event/event.h"
#include "kernel/ipc/ipc.h"

#include "kernel/irq/irq_private.h"
#include "kernel/syscall/diag.h"

extern int16_t ipc_invoke(uint16_t entry, struct kos_ipc_frame *frame);
extern int16_t ipc_invoke_here(uint16_t entry, struct kos_ipc_frame *frame);
#include "kernel/memory/mk2/pages.h"

/* The driver domain's pages, by domain logical page; entry 7 is the common
 * page, so the whole 64 KiB resolves (kernel/driver/driver_loader.c
 * fills it). */
uint8_t kos_driver_domain[KOS_DAT_ENTRIES];

/* The hot tier the domain maps at entries 3-6 (architecture 5.2). */
#define IPC_DRIVER_HOT_BASE 0x6000u
#define IPC_DRIVER_HOT_END  0xE000u

/* The bulk-map span: 0 closed, 1 open; the page-0 entry it replaced; the
 * spans the endpoint return path had to close (a driver fault). */
static uint8_t ipc_bulk_open;
static uint8_t ipc_bulk_saved[KOS_DAT_SAVE_SIZE(1u)];
uint16_t ipc_bulk_faults;
int16_t ipc_bulk_map(void);
void ipc_bulk_unmap(void);
/* The staging buffer (kernel/syscall.c). */
extern uint8_t kos_user_copy_staging[];


/* Frames and descriptors are bounded tables in fixed data.  The endpoint
 * table holds one record per endpoint of the image's whole boot set plus
 * the nucleus FILE provider: production declares eight drivers with nine
 * endpoints (hid serves the keyboard and the mouse) and the IPC acceptance
 * image eight drivers with eight, so the capacity keeps headroom over the
 * largest set an image builds. */
#define IPC_ENDPOINT_MAX 12u
#define IPC_DESC_MAX 4u

struct ipc_endpoint {
	uint16_t dispatch; /* driver dispatch entry in the owner's domain */
	uint8_t class;
	uint8_t instance;
	uint8_t flags;
	uint8_t version;
	uint8_t number;    /* host-assigned endpoint number (1..N) */
	uint8_t busy;
	uint16_t bulk_base; /* the owner's bulk extent in the driver domain (5.2) */
	uint16_t bulk_size;
	uint8_t cold[2];    /* an in-process endpoint's cold set (3-4) */
};

static struct ipc_endpoint endpoints[IPC_ENDPOINT_MAX];
static uint8_t endpoint_count;
/* Each endpoint's table slot by number (index + 1; 0 = none): host
 * numbers 1..IPC_ENDPOINT_MAX, in-process numbers from
 * IPC_EP_NUCLEUS_BASE.  The two kinds are installed in any order, so the
 * slot is not the number; without the map every lookup would scan. */
#define IPC_NUCLEUS_SLOTS 4u
static uint8_t host_slot[IPC_ENDPOINT_MAX + 1u];
static uint8_t nucleus_slot[IPC_NUCLEUS_SLOTS];

static void endpoint_map(uint8_t number, uint8_t slot)
{
	if (number <= (uint8_t)IPC_ENDPOINT_MAX) {
		host_slot[number] = slot;
	} else if ((uint8_t)(number - IPC_EP_NUCLEUS_BASE) <
		   (uint8_t)IPC_NUCLEUS_SLOTS) {
		nucleus_slot[(uint8_t)(number - IPC_EP_NUCLEUS_BASE)] = slot;
	}
}

/* The boot bundle the loader hands a driver's init (fixed core, so the
 * driver's window always shows it): the API table and the resolved
 * dependency numbers of the image being brought up. */
uint8_t kos_driver_deps[KOS_IPC_DRIVER_MAX_DEPS];

/* The endpoint being dispatched at each call level: api_bulk_read resolves
 * the calling driver from the innermost entry (drivers register one
 * bulk extent each). */
static const struct ipc_endpoint *call_owner[KOS_IPC_MAX_NESTING];

struct ipc_desc {
	uint8_t dir;    /* KOS_IPC_DESC_IN / _OUT */
	uint8_t depth;  /* call level the descriptor belongs to */
	uint8_t latch;  /* caller execution latch (bank and page) */
	uint16_t addr;
	uint16_t length;
	const uint8_t *map; /* the pages the address resolves through, or 0
			     * for a nucleus address (fixed or common) */
};

/* Descriptor copies resolve the captured page list on every transfer. */

static struct ipc_desc descs[IPC_DESC_MAX];

/* The slots in use, one bit each (desc_bit): a slot is captured at a call
 * level and lives until the capturing call releases every slot, so a
 * release is one store, whatever was captured. */
static uint8_t desc_live;
static const uint8_t desc_bit[IPC_DESC_MAX] = { 1u, 2u, 4u, 8u };

/* The one nucleus-owned frame copy: the boundary buffer for the
 * outermost call from the nucleus's cold half, whose frames the driver mapping
 * cannot show.  A syscall's frame is in the caller window, which it does
 * show, so it is passed in place (ipc_syscall_call_object), and nested
 * driver-to-driver calls pass their own frames by reference. */
static struct kos_ipc_frame call_frame;

static uint8_t call_depth;

/* Copy-path counters: one per resolver outcome, so the
 * acceptance replay can attribute every transfer to a path from the
 * outside.  Free-running 16-bit fixed data. */
uint16_t ipc_copy_window;
uint16_t ipc_copy_slow;

/* IRQ ownership state: one driver handler per source, the granularity the
 * bootstrap interface documents (`irq_claim` claims *a* source).  The timer
 * driver owns two channels - its tick and its event timer - and each needs
 * its own in-image handler.  Every handler runs in the driver domain, so the window
 * selection is one constant for all of them. */
uint16_t irq_handler_entry[IRQ_SOURCE_COUNT];
uint16_t irq_handler_context[IRQ_SOURCE_COUNT];
uint8_t ipc_irq_active;

/* The one live borrow (api_borrow): the caller bytes lent as plain
 * memory, its direction and the call level that took it; borrow_len 0
 * is none.  call_args is the syscall's argument block, which lies in the
 * caller's page 0 too, for the overlap refusal. */
static uint16_t borrow_at;
static uint16_t borrow_len;
static uint8_t borrow_dir;
static uint8_t borrow_depth;
static uint16_t call_args;

/* --- copy path helpers -------------------------------------------------- */

/* A driver-domain range: the hot tier every driver's code sees. */
static uint8_t in_driver_window(uint16_t addr, uint16_t length)
{
	return (uint8_t)(length != 0u && addr >= IPC_DRIVER_HOT_BASE &&
			 (uint16_t)(addr + length) <= IPC_DRIVER_HOT_END);
}

/* The pages a driver-side address resolves through: the domain for the
 * hot tier, none for the fixed region and common (an in-process
 * provider's buffers), which every mapping shows.  The bulk tier is
 * reached only through bulk_read/bulk_write. */
static uint8_t driver_side(uint16_t addr, uint16_t length,
			   const uint8_t **map)
{
	uint16_t end = (uint16_t)(addr + length);

	if (length == 0u || (end != 0u && end < addr)) {
		return 0u;
	}
	if (addr >= IPC_DRIVER_HOT_BASE && end != 0u &&
	    end <= IPC_DRIVER_HOT_END) {
		*map = kos_driver_domain;
		return 1u;
	}
	if ((addr >= KOS_NUCLEUS_BASE && end != 0u &&
	     end <= KOS_DRIVER_STACK_BASE) || addr >= KOS_COMMON_BASE) {
		*map = (const uint8_t *)0;
		return 1u;
	}
	return 0u;
}

/* One checked descriptor copy, the one Mk2 path: the caller's buffer page
 * and the driver's buffer page in the copy windows, the bytes moved
 * directly, the windows the domain again after it (kos_driver_copy, on
 * its own stack: a driver may call from a private stack in the
 * windows). */
static int16_t copy_move(const struct ipc_desc *desc, uint16_t driver_addr,
			 uint16_t offset, uint16_t length, uint8_t dir)
{
	const uint8_t *driver_map;
	uint16_t caller_addr;

	if (length == 0u || offset > desc->length ||
	    length > (uint16_t)(desc->length - offset) ||
	    !driver_side(driver_addr, length, &driver_map)) {
		return -KOS_EINVAL;
	}
	caller_addr = (uint16_t)(desc->addr + offset);
	if (dir == KOS_IPC_DESC_IN) {
		kos_driver_copy(desc->map, caller_addr, driver_map,
				driver_addr, length);
	} else {
		kos_driver_copy(driver_map, driver_addr, desc->map,
				caller_addr, length);
	}
	++ipc_copy_window;
	return (int16_t)length;
}

/* --- descriptor capture and lookup -------------------------------------- */

#define desc_release_all() (desc_live = 0u)

/* Capture a bounded caller buffer from its saved page-0 identity. A
 * process address resolves through kos_caller_map page by page, including
 * zones; latch 0 names a nucleus address. Common memory is shared. */
static int8_t desc_capture(uint8_t latch, uint16_t addr, uint16_t length,
			   uint8_t dir)
{
	uint8_t index;

	if (length == 0u || length > KOS_IPC_DESC_MAX || dir > 1u) {
		return (int8_t)-1;
	}
	if (addr < KOS_USER_BUFFER_BASE ||
	    (uint32_t)addr + length > 0x10000u) {
		return (int8_t)-1;
	}
	for (index = 0u; index < IPC_DESC_MAX; ++index) {
		if ((desc_live & desc_bit[index]) == 0u) {
			desc_live |= desc_bit[index];
			descs[index].dir = dir;
			descs[index].depth = call_depth;
			descs[index].latch = latch;
			descs[index].addr = addr;
			descs[index].length = length;
			descs[index].map = (latch != 0u)
				? kos_caller_map() : (const uint8_t *)0;
			return (int8_t)index;
		}
	}
	return (int8_t)-1;
}

/* A descriptor id is valid only for calls deeper than its capture level:
 * the caller's ids stay live down the chain, and no driver can name a
 * descriptor of its own level or a forged id. */
static struct ipc_desc *desc_lookup(uint8_t id)
{
	if (id >= IPC_DESC_MAX) {
		return (struct ipc_desc *)0;
	}
	if ((desc_live & desc_bit[id]) == 0u || descs[id].depth >= call_depth) {
		return (struct ipc_desc *)0;
	}
	return &descs[id];
}

/* --- endpoint registration, lookup and dispatch -------------------------- */

/* The endpoint a handle names.  The handle is the host-assigned endpoint
 * number (architecture 5.3): the loader installs the records in number
 * order, so the slot is the number's index and the stored number confirms
 * the record. */
static struct ipc_endpoint *endpoint_for(uint8_t handle)
{
	/* The slot maps answer, confirmed by the stored number; a number
	 * outside both ranges falls back to a scan.  Every call resolves an
	 * endpoint. */
	struct ipc_endpoint *ep;
	uint8_t slot = 0u;
	uint8_t left;

	if (handle == 0u) {
		return (struct ipc_endpoint *)0;
	}
	if (handle <= (uint8_t)IPC_ENDPOINT_MAX) {
		slot = host_slot[handle];
	} else if ((uint8_t)(handle - IPC_EP_NUCLEUS_BASE) <
		   (uint8_t)IPC_NUCLEUS_SLOTS) {
		slot = nucleus_slot[(uint8_t)(handle - IPC_EP_NUCLEUS_BASE)];
	}
	if (slot != 0u) {
		ep = &endpoints[(uint8_t)(slot - 1u)];
		if (ep->number == handle) {
			return ep;
		}
	}
	ep = endpoints;
	for (left = endpoint_count; left != 0u; --left) {
		if (ep->number == handle) {
			return ep;
		}
		++ep;
	}
	return (struct ipc_endpoint *)0;
}

uint8_t ipc_endpoint_flags(uint8_t number)
{
	const struct ipc_endpoint *ep = endpoint_for(number);

	return (ep != (const struct ipc_endpoint *)0) ? ep->flags : 0u;
}

/* Install one host-built endpoint record (architecture 5.3).  Only the
 * loader calls this, before any driver code runs; the checks protect the
 * nucleus table and the fixed driver window. */
int8_t ipc_install_endpoint(const struct ipc_endpoint_record *record)
{
	struct ipc_endpoint *ep;

	/* The loader already checked the record against the container; the
	 * checks here protect the nucleus table (capacity, uniqueness) and
	 * the call machinery (a dispatch entry inside the driver window).
	 * The table also holds the in-process provider endpoints, which are
	 * installed above the host range, so uniqueness - not
	 * "slot == number - 1" - is the invariant. */
	if (endpoint_count >= IPC_ENDPOINT_MAX ||
	    endpoint_for(record->number) != (struct ipc_endpoint *)0) {
		return (int8_t)(-KOS_ENOSPC);
	}
	if (record->entry < IPC_DRIVER_HOT_BASE ||
	    record->entry >= IPC_DRIVER_HOT_END) {
		return (int8_t)(-KOS_EINVAL);
	}
	ep = &endpoints[endpoint_count];
	ep->dispatch = record->entry;
	ep->class = record->class;
	ep->instance = record->instance;
	ep->flags = record->flags;
	ep->version = record->version;
	ep->number = record->number;
	ep->busy = 0u;
	ep->bulk_base = record->bulk_base;
	ep->bulk_size = record->bulk_size;
	++endpoint_count;
	endpoint_map(record->number, endpoint_count);
	return 0;
}

/* The bound instance the dispatch that is running was entered for (see the
 * in-process endpoint block below). */
static uint8_t nucleus_call_handle;
static uint8_t nucleus_call_object;

static int16_t ipc_call_endpoint(uint8_t number, struct kos_ipc_frame *frame);
static int16_t api_copy(uint8_t id, uint16_t offset, uint16_t driver_addr,
			uint16_t length, uint8_t dir);

/* A span never outlives the operation that opened it (architecture 5.2):
 * a dispatch that returns with one open is closed here and counted. */
static void ipc_span_close(void)
{
	if (ipc_bulk_open != 0u) {
		ipc_bulk_unmap();
		++ipc_bulk_faults;
	}
	/* Nor does a borrow outlive the dispatch that took it. */
	if (borrow_depth >= call_depth) {
		borrow_len = 0u;
	}
}

/* The driver domain's hot tier at system entries 3-6, unless they show it
 * already (a driver-to-driver call).  `saved` records what they showed, and
 * domain_leave puts it back. */
#define IPC_DOMAIN_SAVE KOS_DAT_SAVE_SIZE(KOS_DRIVER_DOMAIN_ENTRIES)
#define IPC_DOMAIN_SPAN KOS_DAT_SPAN(KOS_DRIVER_DOMAIN_FIRST_ENTRY, \
				     KOS_DRIVER_DOMAIN_ENTRIES)
#define domain_enter(saved) \
	kos_dat_span_enter(&kos_driver_domain[KOS_DRIVER_DOMAIN_FIRST_ENTRY], \
			   IPC_DOMAIN_SPAN, (saved))
#define domain_leave(saved) kos_dat_span_restore(saved)

/* Invoke one dispatch entry (call_depth counts this call).  An in-process
 * endpoint runs on the caller's stack with the cold set it was installed
 * from at entries 3-4.  A driver runs with the domain mapped (already, for
 * a driver-to-driver call: the near-direct path) and, at the outermost
 * call, on the driver stack. */
static int16_t invoke_endpoint(const struct ipc_endpoint *ep,
			       struct kos_ipc_frame *frame)
{
	uint8_t saved[IPC_DOMAIN_SAVE];
	uint8_t mapped;
	int16_t result;

	if ((ep->flags & IPC_EP_NUCLEUS) != 0u) {
		int16_t (*dispatch)(uint8_t, uint8_t,
				    struct kos_ipc_frame *);

		mapped = kos_dat_span_enter(ep->cold,
					    KOS_DAT_SPAN(KOS_COLD_FIRST_ENTRY,
							 2u), saved);
		dispatch = (int16_t (*)(uint8_t, uint8_t,
					struct kos_ipc_frame *))ep->dispatch;
		result = dispatch(nucleus_call_handle, nucleus_call_object,
				  frame);
		if (mapped) {
			kos_dat_span_restore(saved);
		}
		return result;
	}
	mapped = domain_enter(saved);
	if (call_depth != 1u) {
		result = ipc_invoke_here(ep->dispatch, frame);
	} else {
		result = ipc_invoke(ep->dispatch, frame);
	}
	ipc_span_close();
	if (mapped) {
		domain_leave(saved);
	}
	return result;
}

/* Dispatch one call.  At the outermost level (call_depth == 0) the caller
 * may be an application or cold nucleus code whose frame is outside the
 * driver window, so it works on the fixed boundary buffer the callers
 * stage into.  Every nested call - a resident driver calling a resolved
 * peer - is near-direct (architecture 4.9): the caller's own frame is
 * passed by reference, the window already shows the driver domain, and neither a
 * frame copy nor a bank switch happens. */
static int16_t ipc_call_endpoint(uint8_t handle, struct kos_ipc_frame *frame)
{
	struct ipc_endpoint *ep = endpoint_for(handle);
	int16_t result;

	if (ep == (struct ipc_endpoint *)0) {
		return -KOS_EINVAL;
	}
	if (ep->busy && (ep->flags & KOS_IPC_EP_REENTRANT) == 0u) {
		return -KOS_EBUSY;
	}
	if (call_depth >= KOS_IPC_MAX_NESTING) {
		return -KOS_ENOSPC;
	}
	ep->busy = 1u;
	call_owner[call_depth] = ep;
	++call_depth;
	result = invoke_endpoint(ep, frame);
	--call_depth;
	ep->busy = 0u;
	frame->status = result;
	return result;
}

/* --- in-process (nucleus) endpoints ------------------------------------- */

/* ipc_call_object() writes the nucleus identity statics immediately before
 * the dispatch and invoke_endpoint()'s nucleus branch reads them; every
 * other entry (a driver calling a dependency, nucleus code calling a
 * class) leaves them zero, because neither has a handle table entry. */

/* Install one in-process endpoint.  The nucleus calls this at
 * initialization with a number from the reserved range above the
 * host-assigned driver numbers. */
int8_t ipc_install_nucleus_endpoint(uint8_t number, uint8_t flags,
				    int16_t (*dispatch)(uint8_t handle,
							uint8_t object,
							struct kos_ipc_frame *frame))
{
	struct ipc_endpoint *ep;

	if (endpoint_count >= IPC_ENDPOINT_MAX || number == 0u ||
	    number < IPC_EP_NUCLEUS_BASE || dispatch == (void *)0 ||
	    endpoint_for(number) != (struct ipc_endpoint *)0 ||
	    (flags & (uint8_t)~KOS_IPC_EP_REENTRANT) != 0u) {
		return (int8_t)(-KOS_EINVAL);
	}
	ep = &endpoints[endpoint_count];
	ep->dispatch = (uint16_t)dispatch;
	ep->class = 0u;
	ep->instance = 0u;
	ep->flags = (uint8_t)(flags | IPC_EP_NUCLEUS);
	ep->version = 0u;
	ep->number = number;
	ep->busy = 0u;
	ep->bulk_base = 0u;
	ep->bulk_size = 0u;
	/* The installer runs in the dispatch's cold set (config/
	 * residency-mk2.json keeps the provider with its installer). */
	ep->cold[0] = ((volatile uint8_t *)KOS_DAT_SYSTEM)
		[KOS_COLD_FIRST_ENTRY];
	ep->cold[1] = ((volatile uint8_t *)KOS_DAT_SYSTEM)
		[KOS_COLD_FIRST_ENTRY + 1u];
	++endpoint_count;
	endpoint_map(number, endpoint_count);
	return 0;
}

/* Dispatch one call to a bound instance (the object family's SYS_CALL). */
int16_t ipc_call_object(uint8_t endpoint, uint8_t object, uint8_t handle,
			struct kos_ipc_frame *frame)
{
	int16_t result;

	nucleus_call_handle = handle;
	nucleus_call_object = object;
	result = ipc_call_endpoint(endpoint, frame);
	nucleus_call_handle = 0u;
	nucleus_call_object = 0u;
	return result;
}

/* Descriptor copy for a nucleus endpoint: the staged bytes in the common
 * staging block land in the caller buffer through the same checked copy
 * resolver a driver-domain driver uses. */
int16_t ipc_nucleus_copy_out(uint8_t desc, uint16_t offset, uint16_t length)
{
	return api_copy(desc, offset, (uint16_t)kos_user_copy_staging, length,
			KOS_IPC_DESC_OUT);
}

/* --- nucleus-side calls -------------------------------------------------- */

/* The cold half's way into a driver: the same endpoint dispatch a syscall
 * takes, entered without a gate latch, so the frame carries no descriptor
 * (a nucleus caller has no caller buffer to name).  The cold caller's frame
 * is staged through the fixed boundary buffer, the one frame a driver's
 * window always shows. */
int16_t ipc_nucleus_call(uint8_t handle, struct kos_ipc_frame *frame)
{
	int16_t result;

	if (frame == (struct kos_ipc_frame *)0) {
		return -KOS_EINVAL;
	}
	call_frame = *frame;
	result = ipc_call_endpoint(handle, &call_frame);
	*frame = call_frame;
	frame->status = result;
	return result;
}

/* Nucleus-side calls with a caller buffer at the current (outermost) call
 * level: the frame is staged in the fixed boundary buffer the driver
 * window always shows, the descriptor is captured for the duration of the
 * call, and both callers run on the driver stack. */
static int16_t ipc_nucleus_call_desc(uint8_t handle, struct kos_ipc_frame *frame,
				     uint8_t latch, uint16_t addr,
				     uint16_t length, uint8_t dir)
{
	int8_t id;
	int16_t result;

	if (frame == (struct kos_ipc_frame *)0) {
		return -KOS_EINVAL;
	}
	desc_release_all();
	id = desc_capture(latch, addr, length, dir);
	if (id < 0) {
		return -KOS_EINVAL;
	}
	call_frame = *frame;
	call_frame.desc = (uint8_t)id;
	result = ipc_call_endpoint(handle, &call_frame);
	*frame = call_frame;
	frame->status = result;
	desc_release_all();
	return result;
}

int16_t ipc_nucleus_call_pages(uint8_t endpoint, uint8_t object,
			       uint8_t handle, struct kos_ipc_frame *frame,
			       const uint8_t *map, uint16_t addr,
			       uint16_t length)
{
	int16_t result;

	if (frame == (struct kos_ipc_frame *)0 || length > KOS_IPC_DESC_MAX) {
		return -KOS_EINVAL;
	}
	desc_release_all();
	call_frame = *frame;
	if (length != 0u) {
		descs[0].dir = KOS_IPC_DESC_OUT;
		descs[0].depth = call_depth;
		descs[0].latch = 0u;
		descs[0].addr = addr;
		descs[0].length = length;
		descs[0].map = map;
		desc_live = desc_bit[0];
		call_frame.desc = 0u;
	}
	result = ipc_call_object(endpoint, object, handle, &call_frame);
	*frame = call_frame;
	frame->status = result;
	desc_release_all();
	return result;
}

int16_t ipc_nucleus_call_gate(uint8_t handle, struct kos_ipc_frame *frame,
			      uint16_t addr, uint16_t length, uint8_t dir)
{
	return ipc_nucleus_call_desc(handle, frame, ipc_gate_latch(), addr,
				     length, dir);
}


/* --- the driver bootstrap interface ------------------------------------ */

/* The entries below are the ones `struct driver_api` (drivers/include/
 * driver.h) hands a resident driver.  They are global on purpose: a
 * driver calls each of them from its own window, where the nucleus shows only
 * the fixed core and the common region, and tools/mapcheck.py pins every
 * exported `api_*` entry to one of those two areas by its map symbol. */

static int16_t api_copy(uint8_t id, uint16_t offset, uint16_t driver_addr,
			uint16_t length, uint8_t dir)
{
	struct ipc_desc *desc;

	if (ipc_irq_active | ipc_bulk_open) {
		return -KOS_EBUSY;
	}
	desc = desc_lookup(id);
	if (desc == (struct ipc_desc *)0 || desc->dir != dir) {
		return -KOS_EINVAL;
	}
	return copy_move(desc, driver_addr, offset, length, dir);
}

int16_t api_call(uint8_t dependency_ref, uint8_t op,
			struct kos_ipc_frame *frame)
{
	if (ipc_irq_active | ipc_bulk_open) {
		return -KOS_EBUSY;
	}
	frame->op = op;
	return ipc_call_endpoint(dependency_ref, frame);
}

int16_t api_copy_in(uint8_t desc, uint16_t offset, uint16_t dst,
			   uint16_t length)
{
	return api_copy(desc, offset, dst, length, KOS_IPC_DESC_IN);
}

int16_t api_copy_out(uint8_t desc, uint16_t offset, uint16_t src,
			    uint16_t length)
{
	return api_copy(desc, offset, src, length, KOS_IPC_DESC_OUT);
}

int16_t api_move(uint16_t src, uint16_t dst, uint16_t length)
{
	if (ipc_irq_active) {
		return -KOS_EBUSY;
	}
	if (!in_driver_window(src, length) || !in_driver_window(dst, length)) {
		return -KOS_EINVAL;
	}
	/* Both ends are mapped (the domain): one LDIR. */
	kos_pages_copy((const uint8_t *)0, src, (const uint8_t *)0, dst,
		       length);
	return (int16_t)length;
}

/* A driver's bulk data uses the logical boot/bulk tier 0000h-5FFFh.
 * kos_driver_copy resolves domain pages on both sides, uses its own stack
 * and restores the driver's copy-window mappings before returning. */
/* One copy inside the domain: both pages through the copy windows, which
 * then show the domain again. */
static int16_t bulk_transfer(uint16_t src, uint16_t dst, uint16_t length)
{
	kos_driver_copy(kos_driver_domain, src, kos_driver_domain, dst,
			length);
	return (int16_t)length;
}

/* The calling driver's bulk range: `length` bytes at `offset` of the
 * extent registered with the endpoint being dispatched, as its driver-domain
 * address, or IPC_BULK_NONE when the range is not wholly inside it (or
 * no driver call is running).  The range ends at or below the hot tier,
 * so the address is never IPC_BULK_NONE itself. */
#define IPC_BULK_NONE 0xFFFFu

static uint16_t bulk_source(uint16_t offset, uint16_t length)
{
	const struct ipc_endpoint *owner;
	uint16_t at;

	if (call_depth == 0u) {
		return IPC_BULK_NONE;
	}
	owner = call_owner[call_depth - 1u];
	if (owner->bulk_size == 0u || length == 0u ||
	    offset > owner->bulk_size ||
	    length > (uint16_t)(owner->bulk_size - offset)) {
		return IPC_BULK_NONE;
	}
	at = (uint16_t)(owner->bulk_base + offset);
	if ((uint32_t)at + length > IPC_DRIVER_HOT_BASE) {
		return IPC_BULK_NONE;
	}
	return at;
}

int16_t api_bulk_read(uint16_t offset, uint16_t dst, uint16_t length)
{
	uint16_t src;

	if (ipc_irq_active | ipc_bulk_open) {
		return -KOS_EBUSY;
	}
	src = bulk_source(offset, length);
	if (src == IPC_BULK_NONE || !in_driver_window(dst, length)) {
		return -KOS_EINVAL;
	}
	return bulk_transfer(src, dst, length);
}

/* The mirror of api_bulk_read: a buffer in the calling driver's window ->
 * its own bulk extent, under the same owner binding and bounds.  A driver
 * keeps run-time data there (the IOC-FAT block cache). */
int16_t api_bulk_write(uint16_t offset, uint16_t src, uint16_t length)
{
	uint16_t dst;

	if (ipc_irq_active | ipc_bulk_open) {
		return -KOS_EBUSY;
	}
	dst = bulk_source(offset, length);
	if (dst == IPC_BULK_NONE || !in_driver_window(src, length)) {
		return -KOS_EINVAL;
	}
	return bulk_transfer(src, dst, length);
}


/* Copy the checked bulk extent directly into the descriptor page list
 * with kos_driver_copy, preserving its own-stack mapping safety. */
int16_t api_bulk_copy_out(uint8_t id, uint16_t offset, uint16_t bulk,
			  uint16_t length)
{
	const struct ipc_desc *desc;
	uint16_t src;
	uint16_t caller_addr;

	if (ipc_irq_active | ipc_bulk_open) {
		return -KOS_EBUSY;
	}
	desc = desc_lookup(id);
	src = bulk_source(bulk, length);
	if (desc == (struct ipc_desc *)0 || desc->dir != KOS_IPC_DESC_OUT ||
	    src == IPC_BULK_NONE || offset > desc->length ||
	    length > (uint16_t)(desc->length - offset)) {
		return -KOS_EINVAL;
	}
	caller_addr = (uint16_t)(desc->addr + offset);
	kos_driver_copy(kos_driver_domain, src, desc->map, caller_addr,
			length);
	++ipc_copy_window;
	return (int16_t)length;
}

static __sfr __at KOS_SIO0B_CTRL ipc_sio_ctrl;
static __sfr __at KOS_SIO0B_DATA ipc_sio_data;

void api_console_putc(uint8_t byte)
{
	/* The early console path stays nucleus-owned and common-resident. */
	early_console_putc((char)byte);
}

int8_t api_console_poll(void)
{
	return (int8_t)((ipc_sio_ctrl & KOS_SIO_RR0_RX_AVAILABLE) != 0u
			? 1 : 0);
}

int8_t api_console_getc(void)
{
	return (int8_t)ipc_sio_data;
}

/* --- IRQ ownership: nucleus vectoring, driver handler ------------------- */

/* The trampoline is assembly (ipc_asm.asm), which reads the three tables
 * above: its path is the interrupt latency of every driver handler. */
extern void ipc_irq_trampoline(void *context);

int8_t api_irq_claim(uint8_t source, uint16_t handler,
			    uint16_t context)
{
	if (source >= IRQ_SOURCE_COUNT ||
	    handler < IPC_DRIVER_HOT_BASE ||
	    handler >= IPC_DRIVER_HOT_END) {
		return (int8_t)(-KOS_EINVAL);
	}
	if (irq_handler_entry[source] != 0u) {
		return (int8_t)(-KOS_EBUSY);
	}
	irq_handler_entry[source] = handler;
	irq_handler_context[source] = context;
	if (irq_claim((irq_source_t)source, ipc_irq_trampoline,
		      (void *)(uint16_t)source) != IRQ_OK) {
		irq_handler_entry[source] = 0u;
		return (int8_t)(-KOS_EBUSY);
	}
	return 0;
}

int8_t api_irq_release(uint8_t source)
{
	if (source >= IRQ_SOURCE_COUNT ||
	    irq_release((irq_source_t)source) != IRQ_OK) {
		return (int8_t)(-KOS_ENOENT);
	}
	irq_handler_entry[source] = 0u;
	irq_handler_context[source] = 0u;
	return 0;
}

/* The fixed IPC trampoline maps the driver domain for its handler and
 * restores the exact interrupted DAT entries afterward. */
void api_event_post(uint16_t sub)
{
	uint8_t bank;

	/* The span's own driver may not post; a handler that interrupted a
	 * span posts as from anywhere else (the span is not its state). */
	if (ipc_bulk_open != 0u && ipc_irq_active == 0u) {
		return;
	}
	bank = kos_event_post_bank((uint8_t)(ipc_irq_active ? 1u : 0u));

	kos_event_post(sub, bank);
}

/* The bulk-map span on Mk2: the domain's page 0 at system entry 0 (its
 * 0000h-00FFh carries the low entry stubs, so an NMI or RST there is
 * served), and back.  The span is recorded open before the entry
 * changes. */
int16_t ipc_bulk_map(void)
{
	if (ipc_bulk_open != 0u) {
		return -KOS_EBUSY;
	}
	ipc_bulk_open = 1u;
	(void)kos_dat_span_force(kos_driver_domain, KOS_DAT_SPAN(0u, 1u),
				 ipc_bulk_saved);
	return 0;
}

void ipc_bulk_unmap(void)
{
	if (ipc_bulk_open == 0u) {
		return;
	}
	kos_dat_span_restore(ipc_bulk_saved);
	ipc_bulk_open = 0u;
}

/* The bulk-map span (architecture 5.2).  An interrupt handler cannot open
 * one: the interrupt's exact-latch return would close the mapping and
 * leave the span recorded open. */
int16_t api_bulk_map(void)
{
	if (ipc_irq_active) {
		return -KOS_EBUSY;
	}
	/* A span replaces system entry 0, the alias a borrow lends. */
	if (borrow_len != 0u) {
		return -KOS_EBUSY;
	}
	return ipc_bulk_map();
}

/* Caller memory lent as plain memory (architecture 4.9).  On Mk2 the
 * syscall gate maps the caller's page 0 at system entry 0 for the whole
 * call, and nothing a driver may do while it runs remaps that entry but a
 * bulk-map span, which a borrow excludes both ways; a driver-to-driver
 * call keeps it, and an interrupt or an NMI never remaps it (2.7.6).  So
 * a page-0 buffer is the caller's at its own address for as long as the
 * dispatch runs.  The lent range starts at KOS_IPC_BORROW_BASE (the five
 * bytes the device receive keeps below its buffer are then the caller's)
 * and stays clear of the syscall's argument block, which the nucleus
 * writes the reply into. */
uint8_t *api_borrow(uint8_t id, uint16_t offset, uint16_t length,
		    uint8_t dir, uint16_t *len)
{
	const struct ipc_desc *desc;
	uint16_t at;

	if (ipc_irq_active | ipc_bulk_open || borrow_len != 0u) {
		return (uint8_t *)0;
	}
	desc = desc_lookup(id);
	if (desc == (const struct ipc_desc *)0 || desc->dir != dir ||
	    desc->latch == 0u || length == 0u || offset >= desc->length ||
	    desc->latch != ((volatile const uint8_t *)KOS_DAT_SYSTEM)[0]) {
		return (uint8_t *)0;
	}
	if (length > (uint16_t)(desc->length - offset)) {
		length = (uint16_t)(desc->length - offset);
	}
	at = (uint16_t)(desc->addr + offset);
	if (at < KOS_IPC_BORROW_BASE || at >= KOS_DAT_PAGE_SIZE) {
		return (uint8_t *)0;
	}
	if (length > (uint16_t)(KOS_DAT_PAGE_SIZE - at)) {
		length = (uint16_t)(KOS_DAT_PAGE_SIZE - at);
	}
	if (call_args != 0u &&
	    (uint16_t)(at - 5u) <
		    (uint16_t)(call_args + sizeof(struct kos_ipc_call_args)) &&
	    call_args < (uint16_t)(at + length)) {
		return (uint8_t *)0;
	}
	borrow_at = at;
	borrow_len = length;
	borrow_dir = dir;
	borrow_depth = call_depth;
	*len = length;
	return (uint8_t *)at;
}

void api_borrow_release(void)
{
	borrow_len = 0u;
}

uint8_t *api_borrowed(uint16_t addr, uint16_t length, uint8_t dir)
{
	if (borrow_len != 0u && dir == borrow_dir && addr >= borrow_at &&
	    length <= borrow_len &&
	    (uint16_t)(addr - borrow_at) <= (uint16_t)(borrow_len - length)) {
		return (uint8_t *)addr;
	}
	return (uint8_t *)0;
}

static const struct driver_api ipc_api = {
	api_call,
	api_copy_in,
	api_copy_out,
	api_move,
	api_bulk_read,
	api_bulk_write,
	api_console_putc,
	api_console_poll,
	api_console_getc,
	api_irq_claim,
	api_irq_release,
	api_event_post,
	api_bulk_map,
	ipc_bulk_unmap,
	api_bulk_copy_out,
	api_borrow,
	api_borrow_release,
	api_borrowed,
};

/* The bootstrap bundle lives in fixed nucleus data and stays visible
 * while the driver domain is mapped. */
static struct driver_boot driver_boot_bundle = {
	&ipc_api,
	kos_driver_deps,
};

/* The boot bundle a driver init entry receives in HL; the loader installs
 * the resolved dependency numbers into kos_driver_deps before each init
 * (architecture 5.3). */
const struct driver_boot *driver_boot(void)
{
	return &driver_boot_bundle;
}

/* Run a driver's boot entry (`boot` set: masked, with the domain's page 0
 * at system entry 0 as well, the boot tier's view) or its init entry
 * (HL = `arg`, the boot bundle) once, with the domain mapped, on the
 * caller's stack (the boot stack, common).  Returns the entry's A, the
 * init's status. */
uint8_t ipc_driver_run(uint16_t entry, uint16_t arg, uint8_t boot)
{
	uint8_t saved[IPC_DOMAIN_SAVE];
	uint8_t page0[KOS_DAT_SAVE_SIZE(1u)];
	uint8_t mapped;
	uint8_t token = 0u;
	uint8_t status;

	if (boot) {
		token = irq_arch_lock();
		(void)kos_dat_span_force(kos_driver_domain,
					 KOS_DAT_SPAN(0u, 1u), page0);
	}
	mapped = domain_enter(saved);
	status = ((uint8_t (*)(uint16_t))entry)(arg);
	if (mapped) {
		domain_leave(saved);
	}
	if (boot) {
		kos_dat_span_restore(page0);
		irq_arch_unlock(token);
	}
	return status;
}

/* --- syscall entry ------------------------------------------------------- */

/* The syscall body resolved the bound handle to the endpoint and the
 * provider object first, so the block's `handle` rides along only for an
 * in-process provider that reads its instance from it. */
int16_t ipc_syscall_call_object(struct kos_ipc_call_args *args,
				uint8_t endpoint, uint8_t object)
{
	uint8_t id = KOS_IPC_DESC_NONE;
	int16_t result;

	desc_release_all();
	if (args->length != 0u) {
		int8_t got = desc_capture(ipc_gate_latch(), args->buffer,
					  args->length, args->direction);

		if (got < 0) {
			args->status = -KOS_EINVAL;
			return -KOS_EINVAL;
		}
		id = (uint8_t)got;
	}
	/* The block is in the caller window (the syscall body checked it),
	 * which the driver mapping shows too, so the frame is passed in
	 * place: the reply lands where the caller reads it, with no frame
	 * copy in either direction.  The bound instance rides along as in
	 * ipc_call_object. */
	args->frame.desc = id;
	nucleus_call_handle = args->handle;
	nucleus_call_object = object;
	call_args = (uint16_t)args;
	result = ipc_call_endpoint(endpoint, &args->frame);
	call_args = 0u;
	nucleus_call_handle = 0u;
	nucleus_call_object = 0u;
	args->status = result;
	desc_release_all();
	return result;
}
