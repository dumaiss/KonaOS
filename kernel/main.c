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
 * 2. Initialize VFS/manifest drivers before claiming console availability; fatal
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

	early_console_puts("KonaOS 0.0\r\n");
	early_console_puts("platform: Zephyr-80\r\n");
	early_console_puts("kernel entry: OK\r\n");
	early_console_puts("serial: OK\r\n");

	/*
	 * The early console above stays authoritative: it, and the panic
	 * path, work with no driver at all.  The resident driver set loads
	 * from the recovery store, and the console driver - if the store
	 * booted one - becomes what the boot path prints through.  Load
	 * diagnostics go to the early console before any driver output.
	 */
	{
		/* Phase 2: Initialize VFS/manifest drivers before claiming console availability;
		 * fatal failure halts.
		 */
		uint8_t driver_failures = kernel_boot_drivers();

		if (driver_failures != 0) {
			/*
			 * A required driver failed to initialize: the loader
			 * named it on the early console.  The boot fails
			 * here, before the launcher (5.3).
			 */
			early_console_puts("console: driver failed\r\n");
			__asm__("di");
			for (;;) {
				__asm__("halt");
			}
		} else if (kernel_console_handle() == 0u) {
			early_console_puts("console: unbound\r\n");
		} else {
			static const char console_ok[] =
				"console: driver OK\r\n";

			if (kernel_console_write(console_ok,
						 (uint16_t)(sizeof(console_ok) -
							    1u)) != 0) {
				early_console_puts("console: unavailable\r\n");
			}
		}
	}

	/*
	 * boot launcher: exec the configured program through the
	 * process path; normal exits are reported and the program is
	 * re-executed (see kernel_boot_launcher above).
	 */
	/* Phase 3: Transfer to nonreturning synchronous program policy after
	 * initialization.
	 */
	kernel_boot_launcher();

	__asm__("di");
	for (;;) {
		__asm__("halt");
	}
}
