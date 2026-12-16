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
#include "driver_bindings.h"

extern const struct kos_view sr_views[SR_VIEW_MAX];

/**
 * Publish supplied one-based slot for a host or reserved nucleus endpoint
 * number; unsupported number ranges have no direct-map entry and use
 * endpoint_for scanning. Loader serializes table mutation.
 */
void endpoint_map(uint8_t number, uint8_t slot)
{
	if (number <= (uint8_t)IPC_ENDPOINT_MAX) {
		ipc_host_slot[number] = slot;
	} else if ((uint8_t)(number - IPC_EP_NUCLEUS_BASE) <
		   (uint8_t)IPC_NUCLEUS_SLOTS) {
		ipc_nucleus_slot[(uint8_t)(number - IPC_EP_NUCLEUS_BASE)] = slot;
	}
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
 * and bind its CODE, DATA and bulk extent permanently; reject full/duplicate table with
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
	 * machinery (a dispatch entry inside the driver window). The table also holds
	 * the in-process provider endpoints, which are installed above the host
	 * range, so uniqueness - not "slot == number - 1" - is the invariant.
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
	return 0;
}

