/* Serialized endpoint and publication metadata installation. */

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
#include "kernel/memory/pages.h"
#include "kernel/memory/view.h"

#include "kernel/ipc/ipc_private.h"
#include "mod.h"
#include "driver_bindings.h"

extern const struct kos_view sr_views[SR_VIEW_MAX];

/* The ROMFS FILE endpoint's row (kernel/ipc/ipc_layout.h) is never a host
 * driver's: the loader refuses numbers above MOD_MAX_IMAGES, and the host
 * table holds IPC_ENDPOINT_MAX rows. */
_Static_assert(IPC_EP_ROMFS > MOD_MAX_IMAGES && IPC_EP_ROMFS > IPC_ENDPOINT_MAX &&
	       IPC_EP_ROMFS < IPC_EP_ROWS, "ROMFS endpoint row collides with host numbers");

/**
 * Publish supplied one-based slot for a host endpoint number; other numbers
 * have no direct-map entry and use endpoint_for scanning. Loader serializes
 * table mutation.
 */
void endpoint_map(uint8_t number, uint8_t slot)
{
	if (number <= (uint8_t)IPC_ENDPOINT_MAX) {
		ipc_host_slot[number] = slot;
	}
}

/**
 * Fill channel-call endpoint row number from a register-ABI record: the
 * CODE pair of its binding view, the driver-state page at window 5 and the
 * extension page at window 6 when the binding requests them (0 = none), the
 * handler and the MOD_EP_* flags, when the record is register-ABI
 * (IPC_EP_VERSION_REGISTER). The binding was validated, so the views exist.
 * A number beyond the table has no row.
 */
static void endpoint_row(const struct ipc_endpoint_record *record)
{
	struct ipc_ep_row *row;
	const uint8_t *code = sr_views[(uint8_t)record->binding >> 3].pages;

	if ((record->version & IPC_EP_VERSION_REGISTER) == 0u ||
	    record->number >= IPC_EP_ROWS) {
		return;
	}
	row = &ipc_ep[record->number];
	row->code4 = code[1];
	row->data5 = (record->binding & IPC_DATA_PRIMARY)
		? sr_views[KOS_BIND_DRIVER_STATE_DATA_ID >> 3].pages[0] : 0u;
	row->data6 = (record->binding & IPC_DATA_EXTENSION)
		? sr_views[KOS_BIND_DRIVER_EXTENSION_DATA_ID >> 3].pages[0] : 0u;
	row->entry = record->entry;
	row->flags = record->flags;
	row->busy = 0u;
	row->code3 = code[0]; /* last: a nonzero CODE3 publishes the row */
}

/**
 * Confirm a generated pinned ID resolves to a selected view of the required
 * kind. Boot publishes these rows before opening the recovery driver table.
 */
static uint8_t driver_view_present(uint8_t id, uint8_t code_flag)
{
	const struct kos_view *view = &sr_views[id >> 3];

	return view->pid == SR_OWNER &&
		(view->gen & (KOS_VIEW_CODE | KOS_VIEW_GEN_MASK)) ==
			(code_flag | (id & KOS_VIEW_GEN_MASK));
}

/**
 * Validate the logical PC and binding encoding against the published native
 * CODE and any requested DATA views. Missing configured providers cannot be
 * substituted by reserved IDs for another composition.
 */
uint8_t ipc_driver_binding_valid(uint16_t entry, uint16_t binding)
{
	uint8_t code = (uint8_t)binding;

	return entry >= IPC_DRIVER_HOT_BASE && entry < IPC_DRIVER_CODE_END &&
		!(binding & 0xFC00u) &&
		(code == KOS_BIND_DRIVER_FILE_CODE_ID || code == KOS_BIND_DRIVER_UI_CODE_ID ||
		 code == KOS_BIND_DRIVER_SMALL_CODE_ID) &&
		driver_view_present(code, KOS_VIEW_CODE) &&
		(!(binding & IPC_DATA_PRIMARY) ||
		 driver_view_present(KOS_BIND_DRIVER_STATE_DATA_ID, 0u)) &&
		(!(binding & IPC_DATA_EXTENSION) ||
		 driver_view_present(KOS_BIND_DRIVER_EXTENSION_DATA_ID, 0u));
}

/**
 * Verify a bulk record against the generated boot selection and the allocator's
 * ownership of each physical page consumed by its byte extent. NONE accepts
 * zero size. The boot loader serializes this read with endpoint installation.
 */
static uint8_t driver_bulk_present(uint8_t kind, uint16_t size)
{
	static const uint8_t font_pages[] = KOS_DRIVER_FONT_PAGES;
	static const uint8_t cache_pages[] = KOS_DRIVER_CACHE_PAGES;
	static const struct {
		const uint8_t *pages;
		uint8_t count;
	} backing[] = {
		{cache_pages, KOS_DRIVER_CACHE_BOOT_PAGES},
		{font_pages, KOS_DRIVER_FONT_BOOT_PAGES}
	};
	const uint8_t *pages;
	uint8_t count;
	uint8_t index;

	if (kind == IPC_BULK_NONE) {
		return size == 0u;
	}
	if (kind > IPC_BULK_FONT || size == 0u) {
		return 0u;
	}
	index = kind - IPC_BULK_CACHE;
	count = (uint8_t)(((size - 1u) >> KOS_DAT_PAGE_SHIFT) + 1u);
	if (count > backing[index].count) {
		return 0u;
	}
	pages = backing[index].pages;
	do {
		uint8_t page = *pages++;

		if (page < KOS_DAT_SRAM_FIRST ||
		    kos_page_owner[page - KOS_DAT_SRAM_FIRST] != KOS_PAGE_OWNER_NUCLEUS) {
			return 0u;
		}
	} while (--count != 0u);
	return 1u;
}

/**
 * Install a borrowed nonnull host record during serialized boot. Copy metadata
 * and bind its CODE, DATA and bulk extent permanently; a register-ABI record
 * (IPC_EP_VERSION_REGISTER) also gets its channel-call endpoint row; reject full/duplicate table with
 * ENOSPC or an invalid dispatch, binding or unbacked bulk extent with EINVAL. Number-zero rejection
 * belongs to the loader, not this function. No allocation or rollback of prior
 * records.
 */
int8_t ipc_install_endpoint(const struct ipc_endpoint_record *record)
{
	struct ipc_endpoint *ep;

	/*
	 * The loader already checked the record against the container; the checks
	 * here protect the nucleus table (capacity, uniqueness) and the call
	 * machinery (a dispatch entry inside the driver window). Images install in
	 * load order, so uniqueness - not "slot == number - 1" - is the invariant.
	 */
	if (endpoint_count >= IPC_ENDPOINT_MAX ||
	    endpoint_for(record->number) != (struct ipc_endpoint *)0) {
		return (int8_t)(-KOS_ENOSPC);
	}
	if (!ipc_driver_binding_valid(record->entry, record->binding) ||
	    !driver_bulk_present(record->bulk, record->bulk_size)) {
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
	ep->binding = record->binding;
	ep->bulk = record->bulk;
	ep->bulk_size = record->bulk_size;
	++endpoint_count;
	endpoint_map(record->number, endpoint_count);
	endpoint_row(record);
	return 0;
}

