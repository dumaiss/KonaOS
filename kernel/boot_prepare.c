/* One-shot serial and memory preparation before runtime services are enabled. */
#include "kernel.h"
#include "kernel/main_policy.h"
#include "kernel/memory/pages.h"
#include "kernel/memory/view_layout.h"
#include "kos/errno.h"

/** Publish pinned views and boot objects through the native assembly bootstrap. */
extern int kos_views_bootstrap(const uint8_t *views, const uint8_t *objects);

/*
 * Hardware-smoke host sync.  Diagnostic images built with
 * KOS_SMOKE_HOST_SYNC=1 (the smoke-tested images) replace the blind
 * one-second connect delay with a wait for the host's two-byte sync
 * sequence on SIO0/B before the banner.  On this bench the board's reset
 * line also resets the USB bridge, so the boot log is only capturable if
 * the board holds off until the host has reopened the port and sent the
 * sequence (tools/serial_smoke.py sends it once the port is open and
 * repeats it until the first byte arrives).  Production and every other
 * image compile the gate out.
 */
#ifndef KOS_SMOKE_HOST_SYNC
#define KOS_SMOKE_HOST_SYNC 0
#endif

/**
 * ~1 second no-op delay at kernel entry (Z80 @ 10 MHz, no wait states) so
 * the operator can connect the serial terminal before the banner prints.
 *
 * Cycle math: the inner djnz loop with B=0 runs 256 passes
 * (255*13 + 8 = 3323 cycles); one outer pass is 7 + 3323 + 6 + 4 + 4 + 12
 * = 3356 cycles (3351 on the final pass).  2979 passes plus setup totals
 * 9,997,529 cycles ≈ 1.00 s.  Purely a no-op spin; no I/O is touched.
 *
 * Not static: the host replays (tests/test_m3_sim.py) recognize this symbol
 * to skip the wall-clock delay when replaying kernel_main.
 */
void kernel_serial_connect_delay(void)
{
	__asm__(
		"ld de,#0x0BA3\n"	/* 2979 outer passes */
		"100$:\n"
		"ld b,#0x00\n"		/* 256 inner passes */
		"101$:\n"
		"djnz 101$\n"
		"dec de\n"
		"ld a,d\n"
		"or e\n"
		"jr nz,100$\n"
	);
}

/**
 * At exclusive kernel entry, verify DAT control mirror selects system, system
 * page-zero identity, fixed nucleus pages and shared system/working common
 * page. Mirrors must already be initialized by bootstrap; this is a
 * software-mirror consistency assertion, not a hardware register readback.
 * Return one for a matching map and zero for a mismatch. No mutation.
 */
static uint8_t kernel_system_map_valid(void)
{
	volatile const uint8_t *system =
		(volatile const uint8_t *)KOS_DAT_SYSTEM;
	volatile const uint8_t *working =
		(volatile const uint8_t *)KOS_DAT_WORKING;
	uint8_t entry;

	if (*(volatile const uint8_t *)KOS_DAT_CONTROL != KOS_DAT_CTL_SYSTEM ||
	    system[0] != KOS_SYSTEM_PAGE0 ||
	    system[KOS_DAT_ENTRIES - 1u] != KOS_COMMON_PAGE ||
	    working[KOS_DAT_ENTRIES - 1u] != KOS_COMMON_PAGE) {
		return 0;
	}
	for (entry = 0u; entry < 2u; ++entry) {
		if (system[KOS_NUCLEUS_FIRST_ENTRY + entry] !=
		    (uint8_t)(KOS_NUCLEUS_FIRST_PAGE + entry)) {
			return 0;
		}
	}
	return 1;
}

#if KOS_SMOKE_HOST_SYNC
/* TEST-ONLY HOOK: hold the first banner byte until the host is listening.
 * The SIO0/B receiver is live from early_console_init (boot/start.asm);
 * the channel reset that follows a board reset clears any stale bytes, so
 * the wait is only entered on a fresh boot.  The two-state scan discards
 * every byte that does not continue the sequence, which makes repeated
 * sends and glitch bytes harmless. */
static __sfr __at KOS_SIO0B_CTRL kernel_host_sync_ctrl;
static __sfr __at KOS_SIO0B_DATA kernel_host_sync_data;

static void kernel_host_sync_wait(void)
{
	uint8_t matched_first = 0;

	for (;;) {
		uint8_t ch;

		while ((kernel_host_sync_ctrl & KOS_SIO_RR0_RX_AVAILABLE)
		       == 0u) {
			/* Nothing has been printed yet. */
		}
		ch = kernel_host_sync_data;
		if (ch == KOS_SMOKE_HOST_SYNC_FIRST) {
			matched_first = 1u;
		} else if (matched_first != 0u &&
			   ch == KOS_SMOKE_HOST_SYNC_SECOND) {
			return;
		} else {
			matched_first = 0u;
		}
	}
}
#endif /* KOS_SMOKE_HOST_SYNC */

/**
 * An image that was started in SRAM keeps its recovery store there: take
 * those pages out of the free memory before anything can allocate. The rest
 * of such an image has been copied and is free. The loader places the image
 * above every fixed page, and below the common page.
 */
static void kernel_reserve_store(void)
{
	uint8_t page = (uint8_t)(kos_image_first + KOS_ROMFS_FIRST_PAGE);
	uint8_t end = (uint8_t)(kos_image_first + kos_image_pages);

	if (kos_image_first < KOS_DAT_SRAM_FIRST) {
		return;
	}
	for (; page != end; ++page) {
		kos_page_owner[page - KOS_DAT_SRAM_FIRST] = KOS_PAGE_OWNER_NUCLEUS;
		--kos_page_free;
	}
}

/**
 * Initialize the pre-service runtime on the common stack with IRQs masked.
 * The linked input carries the manager view IDs, prepared views, boot object
 * rows and a zero-terminated list of reserved SRAM pages, in that order.
 * The boot mapping remains visible throughout. Invalid binding after page
 * reservation is terminal: the allocator is initialized, readiness stays
 * clear and reset reports the refusal without entering services.
 */
int kernel_boot_prepare(const uint8_t *input)
{
	const uint8_t *objects = input + 2u + SR_PINNED_MAX * sizeof(struct kos_view);
	const uint8_t *reserved = objects + SR_BOOT_OBJECTS * SR_OBJECT_SIZE;

#if KOS_SMOKE_HOST_SYNC
	kernel_host_sync_wait();
#else
	kernel_serial_connect_delay();
#endif
	if (!kernel_system_map_valid()) {
		return -KOS_EINVAL;
	}
	kos_pages_init(reserved);
	kernel_reserve_store();
	return kos_views_bootstrap(input, objects);
}
