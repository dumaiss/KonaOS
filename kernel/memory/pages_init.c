/* Startup-only physical page ownership. */
#include "kernel/memory/pages.h"

/**
 * Clear all SRAM ownership, then reserve each distinct valid SRAM page in the
 * zero-terminated nucleus list. Ignore ROM/out-of-range and duplicate entries.
 * Exclusive startup only; count tracks exactly the remaining FREE bytes.
 */
void kos_pages_init(const uint8_t *nucleus)
{
	uint8_t i;

	for (i = 0u; i < KOS_DAT_SRAM_PAGES; ++i) {
		kos_page_owner[i] = KOS_PAGE_OWNER_FREE;
	}
	kos_page_free = KOS_DAT_SRAM_PAGES;
	for (; *nucleus != 0u; ++nucleus) {
		i = (uint8_t)(*nucleus - KOS_DAT_SRAM_FIRST);
		if (i < KOS_DAT_SRAM_PAGES &&
		    kos_page_owner[i] == KOS_PAGE_OWNER_FREE) {
			kos_page_owner[i] = KOS_PAGE_OWNER_NUCLEUS;
			--kos_page_free;
		}
	}
}
