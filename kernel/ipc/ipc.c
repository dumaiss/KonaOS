/*
 * Fixed driver services (drivers/include/driver.h): endpoint metadata, the
 * owner-scoped bulk, IRQ and font-span services, the token-taking bulk copy
 * and borrow, the callback table and driver init.  The channel call, the
 * copy and the peer call themselves are kernel/ipc/ipc_call.asm.
 *
 * The owner of a service call is the endpoint whose request runs now
 * (ipc_owner[ipc_depth - 1]), or at depth 0 the image being initialized:
 * a driver reaches only its own bulk extent, IRQ binding and font.
 */

#include "kos/errno.h"
#include "irq_types.h"
#include "kernel.h"
#include "platform.h"
#include "mod.h"

#include "kernel/event/event.h"
#include "kernel/ipc/ipc.h"
#include "kernel/ipc/ipc_core.h"

#include "kernel/irq/irq_private.h"
#include "kernel/memory/pages.h"
#include "kernel/memory/view.h"
#include "driver_bindings.h"

extern const struct kos_view sr_views[];
const uint8_t *ipc_active_pages(void);

/** Canonical private display and cache storage installed by boot. */
static const uint8_t ipc_font_pages[] = KOS_DRIVER_FONT_PAGES;
static const uint8_t ipc_cache_pages[] = KOS_DRIVER_CACHE_PAGES;

/**
 * Per-endpoint metadata by endpoint number, filled by install; row 0 and
 * rows of absent endpoints stay zero (no bulk, no binding).
 */
struct ipc_ep_meta ipc_ep_meta[IPC_EP_META_ROWS];

/**
 * Loader-owned fixed-core array of resolved endpoint numbers in manifest
 * order, unused tail zero. Overwritten for every image init; driver copies
 * dependencies it retains.
 */
uint8_t kos_driver_deps[KOS_IPC_DRIVER_MAX_DEPS];

/** The endpoint number of the image being initialized at depth 0, else 0. */
static uint8_t ipc_initializing;

/**
 * The font span: 0 closed, 1 open; the page-0 entry it replaced.
 */
static uint8_t ipc_bulk_open;
static uint8_t ipc_bulk_saved;
int16_t ipc_bulk_map(void);
void ipc_bulk_unmap(void);

/**
 * IRQ ownership state: one driver handler per source. The timer driver owns
 * two channels - its tick and its event timer - and each needs its own
 * in-image handler. Claim publishes each handler's prepared mapping.
 */
uint16_t irq_handler_entry[IRQ_SOURCE_COUNT];
/**
 * Driver claim-owned opaque context per IRQ source, consumed by trampoline
 * only for nonzero handler entry; cleared on release.
 */
uint16_t irq_handler_context[IRQ_SOURCE_COUNT];
/** Prepared per-source mapping (windows 3-6) published before the claim. */
uint8_t irq_handler_pages[IRQ_SOURCE_COUNT][4];
/**
 * Set by the trampoline while a driver handler executes, cleared after the
 * exact DAT restore. The copy, peer, bulk and borrow services refuse EBUSY
 * while it is set.
 */
uint8_t ipc_irq_active;

/**
 * The one borrow (kos_borrow): the window it took (0 = none, 5 or 6), the
 * page that window held, and the index of the request that took it.
 * ipc_retire (ipc_call.asm) clears ipc_borrow_window when that request
 * returns, so a recorded borrow always belongs to a live request.
 */
uint8_t ipc_borrow_window;
static uint8_t borrow_saved;
uint8_t ipc_borrow_index;

/**
 * Return the metadata of the endpoint the services act for (the running
 * request's, else the initializing image's), or NULL when none: depth 0
 * outside init, or an endpoint row without metadata (the ROMFS endpoint).
 */
static const struct ipc_ep_meta *ipc_owner_meta(void)
{
	uint8_t number = ipc_initializing;

	if (ipc_depth != 0u) {
		number = ipc_owner[ipc_depth - 1u];
	}
	if (number == 0u || number >= IPC_EP_META_ROWS) {
		return (const struct ipc_ep_meta *)0;
	}
	return &ipc_ep_meta[number];
}

/**
 * Return the MOD_EP_* flags of the channel-call endpoint row number, or
 * zero when the row is empty or the number is out of range; zero also
 * describes an installed endpoint with no flags. Loader owns table
 * lifetime.
 */
uint8_t ipc_endpoint_flags(uint8_t number)
{
	return (number < IPC_EP_ROWS && ipc_ep[number].code3 != 0u)
		       ? ipc_ep[number].flags : 0u;
}

/* --- bulk ---------------------------------------------------------------- */

/**
 * Return the active mapping (a snapshot of the system DAT) for a nonempty
 * range wholly inside the hot driver windows 6000h-DFFFh, else NULL. No
 * mapping change.
 */
static const uint8_t *ipc_hot(uint16_t addr, uint16_t length)
{
	if (length == 0u || addr < IPC_DRIVER_HOT_BASE || addr >= IPC_DRIVER_HOT_END ||
	    length > (uint16_t)(IPC_DRIVER_HOT_END - addr)) {
		return (const uint8_t *)0;
	}
	return ipc_active_pages();
}

/**
 * Validate a nonempty cache range against the owner's cache extent: offset
 * and length stay within it. DAT stays unchanged.
 */
static uint8_t ipc_cache_valid(uint16_t offset, uint16_t length)
{
	const struct ipc_ep_meta *owner = ipc_owner_meta();

	return owner != (const struct ipc_ep_meta *)0 && owner->bulk == IPC_BULK_CACHE &&
		length != 0u && offset <= owner->bulk_size &&
		length <= (uint16_t)(owner->bulk_size - offset);
}

/**
 * Copy an owned cache range from its pinned pages into visible hot storage.
 * An IRQ or font span returns EBUSY. Invalid extent or hot range returns
 * EINVAL. The preserving copy restores the active views and stack.
 */
int16_t api_bulk_read(uint16_t offset, uint16_t dst, uint16_t length)
{
	const uint8_t *map;

	if (ipc_irq_active | ipc_bulk_open) {
		return -KOS_EBUSY;
	}
	map = ipc_hot(dst, length);
	if (map == (const uint8_t *)0 || !ipc_cache_valid(offset, length)) {
		return -KOS_EINVAL;
	}
	kos_driver_copy(ipc_cache_pages, offset, map, dst, length);
	return (int16_t)length;
}

/**
 * Copy visible hot bytes to the owner's cache range. Return EBUSY, EINVAL or
 * the copied length, as api_bulk_read.
 */
int16_t api_bulk_write(uint16_t offset, uint16_t src, uint16_t length)
{
	const uint8_t *map;

	if (ipc_irq_active | ipc_bulk_open) {
		return -KOS_EBUSY;
	}
	map = ipc_hot(src, length);
	if (map == (const uint8_t *)0 || !ipc_cache_valid(offset, length)) {
		return -KOS_EINVAL;
	}
	kos_driver_copy(map, src, ipc_cache_pages, offset, length);
	return (int16_t)length;
}

/**
 * Copy the owner's cache bytes at bulk straight into the OUT buffer of the
 * request named by token, at offset. The caller pages come from the
 * request's slot (the address's logical page and the next), never from the
 * current map. Return length, EBUSY in an IRQ handler or font span, EINVAL
 * for the token, direction, buffer or cache extent.
 */
int16_t kos_bulk_copy_out(uint16_t token, uint16_t offset, uint16_t bulk,
			  uint16_t length)
{
	const struct ipc_slot_image *slot;
	uint8_t map[9];
	uint8_t page;

	if (ipc_irq_active | ipc_bulk_open) {
		return -KOS_EBUSY;
	}
	slot = ipc_request_slot(token);
	if (slot == (const struct ipc_slot_image *)0 ||
	    (slot->dir & IPC_DIR_OUT) == 0u || !ipc_cache_valid(bulk, length) ||
	    offset > slot->length || length > (uint16_t)(slot->length - offset)) {
		return -KOS_EINVAL;
	}
	page = (uint8_t)(slot->addr >> 13);
	map[page] = slot->page0;
	map[(uint8_t)(page + 1u)] = slot->page1;
	kos_driver_copy(ipc_cache_pages, bulk, map, (uint16_t)(slot->addr + offset),
			length);
	return (int16_t)length;
}

/* --- borrow (DESIGN §4.3) ------------------------------------------------ */

/**
 * Drop the borrow of the request running now and map its saved page back;
 * an ancestor's borrow stays recorded. A borrow whose request already
 * returned was cleared by ipc_retire (a peer return restored the caller's
 * windows, and a user return leaves the undeclared window to the next
 * mapper).
 */
static void ipc_borrow_drop(void)
{
	if (ipc_borrow_window != 0u &&
	    (uint8_t)(ipc_borrow_index + 1u) == ipc_depth) {
		if (ipc_borrow_window == 6u) {
			kos_map_data6(borrow_saved);
		} else {
			kos_map_data5(borrow_saved);
		}
		ipc_borrow_window = 0u;
	}
}

/**
 * Map the caller page holding offset of the request's buffer into the DATA
 * window the running endpoint does not declare (6, else 5) and return the
 * window address, the run clamped to the buffer and that page in *len.
 * NULL in an IRQ handler or font span, for a bad token, a direction the
 * request does not grant, an empty run, an endpoint with both DATA windows,
 * or while an ancestor request holds the borrow. A borrow of the running
 * request is replaced.
 *
 * Implementation walkthrough:
 * 1. Refuse the contexts and requests that cannot borrow.
 * 2. Choose the window the endpoint leaves free.
 * 3. Clamp, record the borrow, map the page and return its window address.
 */
uint8_t *kos_borrow(uint16_t token, uint16_t offset, uint16_t length,
		    uint8_t dir, uint16_t *len)
{
	const struct ipc_slot_image *slot;
	const struct ipc_ep_row *row;
	uint16_t at;
	uint16_t room;
	uint8_t page;

	/* Phase 1: context, ancestor borrow, token, direction, extent. */
	if (ipc_irq_active | ipc_bulk_open) {
		return (uint8_t *)0;
	}
	if (ipc_borrow_window != 0u &&
	    (uint8_t)(ipc_borrow_index + 1u) < ipc_depth) {
		return (uint8_t *)0;
	}
	slot = ipc_request_slot(token);
	if (slot == (const struct ipc_slot_image *)0 || dir == 0u ||
	    (slot->dir & dir) != dir || length == 0u || offset >= slot->length) {
		return (uint8_t *)0;
	}
	/* Phase 2: the undeclared window. */
	row = &ipc_ep[ipc_owner[ipc_depth - 1u]];
	if (row->data5 != 0u && row->data6 != 0u) {
		return (uint8_t *)0;
	}
	ipc_borrow_drop();
	/* Phase 3: clamp to the buffer and to the caller page. */
	if (length > (uint16_t)(slot->length - offset)) {
		length = (uint16_t)(slot->length - offset);
	}
	at = (uint16_t)(slot->addr + offset);
	room = (uint16_t)(KOS_DAT_PAGE_SIZE - (at & (KOS_DAT_PAGE_SIZE - 1u)));
	if (length > room) {
		length = room;
	}
	page = ((at ^ slot->addr) & 0xE000u) == 0u ? slot->page0 : slot->page1;
	ipc_borrow_index = (uint8_t)(ipc_depth - 1u);
	*len = length;
	at &= (uint16_t)(KOS_DAT_PAGE_SIZE - 1u);
	if (row->data6 == 0u) {
		ipc_borrow_window = 6u;
		borrow_saved = ((volatile const uint8_t *)KOS_DAT_SYSTEM)[6];
		kos_map_data6(page);
		return (uint8_t *)(0xC000u + at);
	}
	ipc_borrow_window = 5u;
	borrow_saved = ((volatile const uint8_t *)KOS_DAT_SYSTEM)[5];
	kos_map_data5(page);
	return (uint8_t *)(0xA000u + at);
}

/** End the borrow and give its window back; a no-op without one. */
void kos_borrow_release(void)
{
	ipc_borrow_drop();
}

/* --- console, IRQ and event callbacks ------------------------------------ */

/**
 * Early-console SIO0/B control/status port binding; direct reads inspect
 * receive readiness.
 */
static __sfr __at KOS_SIO0B_CTRL ipc_sio_ctrl;
/**
 * Early-console SIO0/B data port binding; direct reads consume a byte.
 */
static __sfr __at KOS_SIO0B_DATA ipc_sio_data;

/**
 * Attempt one common-resident early-console byte; bounded transmitter timeout
 * can silently drop it. No result, allocation or buffer access; independent
 * of resident console ownership.
 */
void api_console_putc(uint8_t byte)
{
	early_console_putc((char)byte);
}

/**
 * Sample SIO0/B RR0 and return 1 when RX data is available, else 0; no byte is
 * consumed. This directly accesses the early-console channel.
 */
int8_t api_console_poll(void)
{
	return (int8_t)((ipc_sio_ctrl & KOS_SIO_RR0_RX_AVAILABLE) != 0u
			? 1 : 0);
}

/**
 * Read SIO0/B data unconditionally and return its byte as int8_t. Caller polls
 * first; high-bit bytes appear negative in this callback type. No readiness
 * check.
 */
int8_t api_console_getc(void)
{
	return (int8_t)ipc_sio_data;
}

/*
 * The trampoline is assembly (ipc_asm.asm), which reads the three tables
 * above: its path is the interrupt latency of every driver handler.
 */
extern void ipc_irq_trampoline(void *context);

/**
 * Claim source with a handler in the owner's CODE pair and a borrowed
 * context. The handler's mapping is the owner image's CODE pair, the
 * driver-state page and the extension page (else the manager page). No
 * owner, an invalid source or entry returns EINVAL, an occupied source or
 * executive refusal EBUSY. Publish entry/context before the executive
 * claim; a failed claim clears the entry only.
 */
int8_t api_irq_claim(uint8_t source, uint16_t handler,
			    uint16_t context)
{
	const struct ipc_ep_meta *owner = ipc_owner_meta();
	uint16_t binding;
	uint8_t *pages;
	const struct kos_view *code;

	if (source >= IRQ_SOURCE_COUNT || owner == (const struct ipc_ep_meta *)0 ||
	    handler < IPC_DRIVER_HOT_BASE || handler >= IPC_DRIVER_CODE_END) {
		return (int8_t)(-KOS_EINVAL);
	}
	if (irq_handler_entry[source] != 0u) {
		return (int8_t)(-KOS_EBUSY);
	}
	binding = owner->binding;
	code = &sr_views[(uint8_t)binding >> 3];
	pages = irq_handler_pages[source];
	pages[0] = code->pages[0];
	pages[1] = code->pages[1];
	pages[2] = sr_views[KOS_BIND_DRIVER_STATE_DATA_ID >> 3].pages[0];
	pages[3] = sr_views[(binding & IPC_DATA_EXTENSION ?
		KOS_BIND_DRIVER_EXTENSION_DATA_ID : KOS_BIND_MANAGER_DATA_ID) >> 3].pages[0];
	irq_handler_entry[source] = handler;
	irq_handler_context[source] = context;
	if (irq_claim((irq_source_t)source, ipc_irq_trampoline,
		      (void *)(uint16_t)source) != IRQ_OK) {
		irq_handler_entry[source] = 0u;
		return (int8_t)(-KOS_EBUSY);
	}
	return 0;
}

/**
 * Release executive source and clear driver entry/context on success. Invalid
 * source or executive refusal returns ENOENT; no owner identity check is added
 * here. Handler must not be executing when its storage is repurposed.
 */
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

/**
 * Post sub through event engine using interrupted/foreground identity. Ignore
 * foreground posts inside a font span; IRQ posts may proceed because that span
 * belongs to interrupted code. Invalid subscription handling belongs to event
 * engine; no queue delivery occurs here.
 */
void api_event_post(uint16_t sub)
{
	uint8_t bank;

	if (ipc_bulk_open != 0u && ipc_irq_active == 0u) {
		return;
	}
	bank = kos_event_post_context((uint8_t)(ipc_irq_active ? 1u : 0u));

	kos_event_post(sub, bank);
}

/* --- font span ------------------------------------------------------------ */

/**
 * Open the font span: map the owner's font extent at system entry 0 and save
 * the prior page. EBUSY in an IRQ handler, for an open span or an owner
 * without a font extent. Fixed execution stays visible throughout.
 */
int16_t api_bulk_map(void)
{
	const struct ipc_ep_meta *owner = ipc_owner_meta();

	if (ipc_irq_active | ipc_bulk_open ||
	    owner == (const struct ipc_ep_meta *)0 || owner->bulk != IPC_BULK_FONT) {
		return -KOS_EBUSY;
	}
	ipc_bulk_open = 1u;
	ipc_bulk_saved = kos_system_page_zero_swap(ipc_font_pages[0]);
	return 0;
}

/**
 * If a span is open, restore saved entry 0 before clearing the open flag; a
 * closed span is a no-op. No IRQ state change or failure result.
 */
void ipc_bulk_unmap(void)
{
	if (ipc_bulk_open == 0u) {
		return;
	}
	(void)kos_system_page_zero_swap(ipc_bulk_saved);
	ipc_bulk_open = 0u;
}

/**
 * Immutable fixed-core callback table in driver_api field order. Boot bundle
 * borrows it for driver lifetime; no dynamic replacement or version
 * negotiation.
 */
const struct driver_api ipc_api = {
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
};

/**
 * The bootstrap bundle lives in fixed nucleus data and stays visible while the
 * driver's CODE and DATA occupy windows 3-6.
 */
static struct driver_boot driver_boot_bundle = {
	&ipc_api,
	kos_driver_deps,
};

/**
 * Map the image of installed endpoint number (its row's CODE pair and
 * declared DATA pages) through the comparing writers, run the hardware boot
 * entry with IRQs masked and init with the bundle, close a span init left
 * open, then map the saved windows 3-6 back.
 *
 * Implementation walkthrough:
 * 1. Save the system mirror's windows 3-6 and map the image.
 * 2. Publish the initializing owner, run boot and init.
 * 3. Close a leaked span, unpublish and restore windows 3-6.
 */
int ipc_driver_initialize(uint8_t number, uint16_t boot_entry,
			  uint16_t init_entry)
{
	const struct ipc_ep_row *row = &ipc_ep[number];
	const uint8_t *mirror = (const uint8_t *)KOS_DAT_SYSTEM;
	uint16_t code = (uint16_t)mirror[3] | ((uint16_t)mirror[4] << 8);
	uint8_t data5 = mirror[5];
	uint8_t data6 = mirror[6];
	uint8_t status = 0u;

	/* Phase 1: the image's windows. */
	kos_map_code((uint16_t)row->code3 | ((uint16_t)row->code4 << 8));
	if (row->data5 != 0u) {
		kos_map_data5(row->data5);
	}
	if (row->data6 != 0u) {
		kos_map_data6(row->data6);
	}
	/* Phase 2: boot and init. */
	ipc_initializing = number;
	if (boot_entry != 0xFFFFu) {
		uint8_t token = irq_arch_lock();

		((void (*)(void))boot_entry)();
		irq_arch_unlock(token);
	}
	if (init_entry != 0xFFFFu) {
		status = ((uint8_t (*)(const struct driver_boot *))init_entry)(&driver_boot_bundle);
	}
	/* Phase 3: restore. */
	ipc_bulk_unmap();
	ipc_initializing = 0u;
	kos_map_code(code);
	kos_map_data5(data5);
	kos_map_data6(data6);
	return status == 0u ? 0 : -KOS_EIO;
}
