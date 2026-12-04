/* KonaOS kernel-private interrupt-registry interface (kernel/irq).
 *
 * The driver-facing interrupt contract is kernel/include/irq_types.h: the
 * `irq_source_t`/`irq_handler_t` types, the logical source enum, and the
 * result codes.  A resident driver claims and releases sources only
 * through the bootstrap interface's `irq_claim`/`irq_release`
 * (drivers/include/driver.h).
 *
 * This header owns the executive lifecycle, the dispatch
 * diagnostics, the platform quiesce hook, and the common-resident
 * interrupt-state lock.  Kernel subsystems include it from this explicit
 * owning path.
 */

#ifndef KONAOS_KERNEL_IRQ_PRIVATE_H
#define KONAOS_KERNEL_IRQ_PRIVATE_H

#include "irq_types.h"

/* Executive lifecycle. */
void irq_init(void);
int irq_claim(irq_source_t source, irq_handler_t handler, void *context);
int irq_release(irq_source_t source);

/* The three dispatch counters as a five-byte record (unexpected, unclaimed
 * little-endian, then the last source), for the diagnostic syscall that
 * publishes them.  Runs in the fixed core: the cold-half body calls it
 * rather than spending the cold half's bytes on the copy. */
void irq_diag_counters(uint8_t *out);

/* Production platform quiesce hook, implemented by the owning CTC
 * driver.  `platform_irq_quiesce` stops one channel (the one an unclaimed
 * interrupt arrived on); `platform_ctc_quiesce_all` stops every physical
 * channel for personality handoff. Native reboot uses IOC RESET.
 * The CTC0 start/stop programming is acceptance-only and lives
 * under tests/target/. */
void platform_irq_quiesce(irq_source_t source);
void platform_ctc_quiesce_all(void);

/* Common-resident interrupt-state lock used by kernel subsystems that
 * mutate shared state (registry, drivers).  irq_arch_lock() disables
 * maskable interrupts and returns the previous IFF state;
 * irq_arch_unlock() re-enables only when that state was enabled. */
uint8_t irq_arch_lock(void);
void irq_arch_unlock(uint8_t enabled);
void irq_arch_init(void);

#endif /* KONAOS_KERNEL_IRQ_PRIVATE_H */
