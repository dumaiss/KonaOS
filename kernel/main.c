/*
 * KonaOS kernel entry.
 *
 * boot/start.asm enters with interrupts disabled, the system DAT
 * selected, a valid common stack, initialized C runtime and early console.
 * Bootstrap checks DAT mirrors and establishes ownership. kernel_main initializes
 * events, real-time routing and IRQs, then starts VFS, drivers and the
 * boot launcher. It does not return.
 */

#include "kernel/syscall/service.h"
#include "kernel.h"
#include "irq_types.h"
#include "romfs.h"
#include "process.h"
#include "mod.h"
#include "boot_program.h"

#include "kernel/event/event.h"

#include "kos/protocol.h"
#include "kos/screen.h"
#include "kos/version.h"

#include "kernel/ipc/ipc.h"
#include "kernel/vfs/vfs.h"
#include "kernel/romfs/endpoint.h"
#include "kernel/irq/irq_private.h"
#include "kernel/memory/pages.h"

#include "kernel/main_policy.h"

/**
 * Enter once from bootstrap with system DAT, initialized C data, common boot
 * stack and IRQs masked. Initialize ownership and event/RT state before IRQ
 * enable, then load drivers and run the synchronous boot launcher forever.
 * Fatal initialization failures halt; no return or hardware acceptance is
 * implied.
 *
 * Implementation walkthrough:
 * 1. Initialize events and RT before irq_init enables IRQs.
 * 2. Initialize VFS/manifest drivers before launching user code; fatal
 * failure halts.
 * 3. Transfer to nonreturning synchronous program policy after initialization.
 */
void kernel_main(void)
{
	/*
	 * The common region arrives as the reset copier wrote it: FFh for
	 * everything the ROM image does not carry, and the image carries no
	 * _COMMON_DATA bytes, so the event table and the per-process flags
	 * are invalid until they are cleared here.  The clear must happen
	 * before interrupts can be enabled - the delivery checks in the
	 * common region (kos_event_irq_exit, kos_event_syscall_exit) read
	 * the table on every interrupt and syscall return, and a warm reboot
	 * can leave the timer driver's channels requesting.  Nothing before
	 * irq_init() unmasks interrupts (irq_init() itself runs `di`), so
	 * this order establishes safe event state before IRQ enable.
	 * SYS_REBOOT attempts IOC-controlled reset; it does not locally jump
	 * to ROM or perform CTC shutdown in this C body.
	 */
	kos_event_init();
	/* A desktop from before the reset has no programs any more. */
	KOS_SCREEN->place = 0u;
	if (process_init()) panic("process backing unavailable");
	/*
	 * The channel-call tables start empty (no endpoint, every channel
	 * free) before any driver installs its endpoint row; the ROMFS FILE
	 * endpoint is published first, so /system binds work before any
	 * resident driver exists.
	 */
	ipc_core_init();
	romfs_endpoint_install();
	/*
	 * The real-time interrupt's vectors before anything can raise an
	 * NMI that is ours to serve (4.12).
	 */
	if (kos_service_invoke(KOS_SERVICE_RT_BOOT, 0u) != 0) {
		panic("real-time setup admission refused");
	}
	irq_init();

	early_console_puts("KonaOS " KOS_VERSION "\r\n");
	early_console_puts("platform: Zephyr-80\r\n");
	early_console_puts("kernel entry: OK\r\n");
	early_console_puts("serial: OK\r\n");

	/* Phase 2. The loader identifies a refused required provider over
	 * polled serial. Halt before publishing any application handles. */
	if (kernel_boot_drivers() != 0) {
		early_console_puts("drivers: startup failed\r\n");
		__asm__("di");
		for (;;) {
			__asm__("halt");
		}
	}
	early_console_puts("drivers: ready\r\n");

	/* Phase 3: Transfer to nonreturning synchronous program policy after
	 * initialization.
	 */
	kernel_boot_launcher();

	__asm__("di");
	for (;;) {
		__asm__("halt");
	}
}
