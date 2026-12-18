/* Serialized endpoint installation: metadata and the channel-call row. */

#include "kos/errno.h"
#include "kernel.h"
#include "platform.h"

#include "kernel/ipc/ipc.h"
#include "kernel/memory/pages.h"
#include "kernel/memory/view.h"

#include "mod.h"
#include "driver_bindings.h"

extern const struct kos_view sr_views[SR_VIEW_MAX];

/* The ROMFS FILE endpoint's row (kernel/ipc/ipc_layout.h) is never a host
 * driver's: the loader refuses numbers above MOD_MAX_IMAGES, and only those
 * have metadata rows. */
_Static_assert(IPC_EP_ROMFS > MOD_MAX_IMAGES && IPC_EP_META_ROWS == MOD_MAX_IMAGES + 1u &&
	       IPC_EP_ROMFS < IPC_EP_ROWS, "ROMFS endpoint row collides with host numbers");

/**
 * Fill channel-call endpoint row number from a checked record: the CODE
 * pair of its binding view, the driver-state page at window 5 and the
 * extension page at window 6 when the binding requests them (0 = none),
 * the handler and the MOD_EP_* flags. The binding was validated, so the
 * views exist. CODE3 is written last: a nonzero CODE3 publishes the row.
 */
static void endpoint_row(const struct ipc_endpoint_record *record)
{
	struct ipc_ep_row *row = &ipc_ep[record->number];
	const uint8_t *code = sr_views[(uint8_t)record->binding >> 3].pages;

	row->code4 = code[1];
	row->data5 = (record->binding & IPC_DATA_PRIMARY)
		? sr_views[KOS_BIND_DRIVER_STATE_DATA_ID >> 3].pages[0] : 0u;
	row->data6 = (record->binding & IPC_DATA_EXTENSION)
		? sr_views[KOS_BIND_DRIVER_EXTENSION_DATA_ID >> 3].pages[0] : 0u;
	row->entry = record->entry;
	row->flags = record->flags;
	row->busy = 0u;
	row->code3 = code[0];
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
 * Install a borrowed checked record during serialized boot: refuse a number
 * outside 1..MOD_MAX_IMAGES or already installed with ENOSPC, a record
 * without MOD_EP_REGISTER, an invalid entry or binding, or an unbacked bulk
 * extent with EINVAL; otherwise fill the endpoint's metadata and publish its
 * channel-call row. No allocation or rollback of prior records.
 */
int8_t ipc_install_endpoint(const struct ipc_endpoint_record *record)
{
	struct ipc_ep_meta *meta;

	if (record->number == 0u || record->number >= IPC_EP_META_ROWS ||
	    ipc_ep[record->number].code3 != 0u) {
		return (int8_t)(-KOS_ENOSPC);
	}
	if ((record->flags & MOD_EP_REGISTER) == 0u ||
	    !ipc_driver_binding_valid(record->entry, record->binding) ||
	    !driver_bulk_present(record->bulk, record->bulk_size)) {
		return (int8_t)(-KOS_EINVAL);
	}
	meta = &ipc_ep_meta[record->number];
	meta->class = record->class;
	meta->instance = record->instance;
	meta->bulk = record->bulk;
	meta->binding = record->binding;
	meta->bulk_size = record->bulk_size;
	endpoint_row(record);
	return 0;
}
