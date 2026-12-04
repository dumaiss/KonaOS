/* Fixed-source native IRQ registry and dispatcher. */
#include "irq_types.h"
#include "platform.h"

#include "irq_private.h"

extern volatile uint8_t irq_active_source;
extern uint8_t irq_kernel_code_end;

static irq_handler_t handlers[IRQ_SOURCE_COUNT];
static void *contexts[IRQ_SOURCE_COUNT];
static uint16_t unexpected;
static uint16_t unclaimed;
static irq_source_t last_source;

/* A registry handler must lie in the fixed nucleus code run. Resident
 * drivers publish their own handler through the driver API; the registry
 * holds the fixed IPC trampoline, which maps and restores their domain. */
static uint8_t handler_is_valid(irq_handler_t handler)
{
	uint16_t address = (uint16_t)handler;

	if (handler != (irq_handler_t)0) {
		if (address >= KOS_NUCLEUS_BASE &&
		    address < (uint16_t)&irq_kernel_code_end) {
			return 1;
		}
	}
	return 0;
}

void irq_init(void)
{
	uint8_t source;

	for (source = 0; source < IRQ_SOURCE_COUNT; ++source) {
		handlers[source] = (irq_handler_t)0;
		contexts[source] = (void *)0;
	}
	unexpected = 0;
	unclaimed = 0;
	last_source = IRQ_SOURCE_COUNT;
	irq_arch_init();
}

int irq_claim(irq_source_t source, irq_handler_t handler, void *context)
{
	uint8_t enabled;
	int result = IRQ_OK;

	if (source >= IRQ_SOURCE_COUNT || !handler_is_valid(handler)) {
		return IRQ_EINVAL;
	}
	enabled = irq_arch_lock();
	if (handlers[source] != (irq_handler_t)0) {
		result = IRQ_EBUSY;
	} else {
		contexts[source] = context;
		handlers[source] = handler;
	}
	irq_arch_unlock(enabled);
	return result;
}

int irq_release(irq_source_t source)
{
	uint8_t enabled;
	int result = IRQ_OK;

	if (source >= IRQ_SOURCE_COUNT) {
		return IRQ_EINVAL;
	}
	enabled = irq_arch_lock();
	if (handlers[source] == (irq_handler_t)0) {
		result = IRQ_ENOENT;
	} else {
		handlers[source] = (irq_handler_t)0;
		contexts[source] = (void *)0;
	}
	irq_arch_unlock(enabled);
	return result;
}

/* Called only by the common assembly gate, in system context on the ISR stack. */
void irq_dispatch(void)
{
	irq_source_t source = irq_active_source;
	irq_handler_t handler;

	last_source = source;
	if (source >= IRQ_SOURCE_COUNT) {
		++unexpected;
		return;
	}
	handler = handlers[source];
	if (handler == (irq_handler_t)0) {
		++unclaimed;
		platform_irq_quiesce(source);
		return;
	}
	handler(contexts[source]);
}

/* Copy the three dispatch counters into a five-byte record - unexpected,
 * unclaimed (little-endian) and the last source - for the diagnostic
 * syscall that publishes them.  The copy lives here, in the fixed core,
 * so the cold-half syscall body only has to call it, and it snapshots
 * with interrupts masked: the counters are written on the ISR stack, and
 * a record must not carry a half-updated pair. */
void irq_diag_counters(uint8_t *out)
{
	uint16_t snapshot;
	uint8_t state = irq_arch_lock();

	snapshot = unexpected;
	out[0] = (uint8_t)(snapshot & 0xFFu);
	out[1] = (uint8_t)(snapshot >> 8);
	snapshot = unclaimed;
	out[2] = (uint8_t)(snapshot & 0xFFu);
	out[3] = (uint8_t)(snapshot >> 8);
	out[4] = (uint8_t)last_source;
	irq_arch_unlock(state);
}
