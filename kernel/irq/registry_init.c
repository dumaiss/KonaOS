/* Startup-only initialization of the IRQ registry and IM2. */
#include "kernel/irq/irq_private.h"

/**
 * Clear callback/context registry and diagnostics before irq_arch_init
 * publishes IM2 and enables IRQs. Initialization requires system mapping and
 * exclusive startup ownership; it is not a preserve-IFF operation.
 */
void irq_init(void)
{
	uint8_t source;

	for (source = 0; source < IRQ_SOURCE_COUNT; ++source) {
		irq_registry_handlers[source] = (irq_handler_t)0;
		irq_registry_contexts[source] = (void *)0;
	}
	irq_registry_unexpected = 0;
	irq_registry_unclaimed = 0;
	irq_registry_last_source = IRQ_SOURCE_COUNT;
	irq_arch_init();
}
