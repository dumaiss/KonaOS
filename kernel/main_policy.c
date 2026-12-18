/*
 * KonaOS kernel entry.
 *
 * boot/start.asm enters with interrupts disabled, the system DAT
 * selected, a valid common stack, initialized C runtime and early console.
 * kernel_main checks the DAT mirrors, reserves nucleus pages, initializes
 * events, real-time routing and IRQs, then starts VFS, drivers and the
 * boot launcher. It does not return.
 */

#include "kernel/syscall/rt.h"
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
#include "kernel/vfs/nucleus_policy.h"
#include "kernel/irq/irq_private.h"
#include "kernel/memory/pages.h"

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
 * Failure-only hardware bring-up aid (never runs on a healthy image):
 * report the raw init status, the DAT control mirror, and the first eight
 * bytes of the first recovery page offset 0 staged by the ROM-access
 * primitive.
 * The observed header bytes help distinguish data corruption from a
 * suspected mapping or page-selection problem; the magic itself may be
 * corrupt, so no particular byte sequence is guaranteed.  The success transcript never sees these lines.
 */
static void romfs_diagnose(int result)
{
	static const char hex[] = "0123456789ABCDEF";
	struct rom_access_req probe;
	uint8_t status;
	uint8_t latch;
	uint8_t i;
	unsigned code = (unsigned)(-result);

	early_console_puts("romfs: init failed, code 0x");
	early_console_putc(hex[(code >> 4) & 0x0F]);
	early_console_putc(hex[code & 0x0F]);
	/* DAT control mirror: 02h selects the system context. */
	latch = *(volatile const uint8_t *)KOS_DAT_CONTROL;
	early_console_puts(", control 0x");
	early_console_putc(hex[(latch >> 4) & 0x0F]);
	early_console_putc(hex[latch & 0x0F]);

	probe.page = KOS_ROMFS_FIRST_PAGE;
	probe.offset = 0;
	probe.length = 8;
	status = rom_access_copy(&probe);
	if (status == 0) {
		early_console_puts(", header");
		for (i = 0; i < 8; ++i) {
			uint8_t b = rom_access_staging[i];

			early_console_putc(' ');
			early_console_putc(hex[(b >> 4) & 0x0F]);
			early_console_putc(hex[b & 0x0F]);
		}
	} else {
		early_console_puts(", probe status 0x");
		early_console_putc(hex[(status >> 4) & 0x0F]);
		early_console_putc(hex[status & 0x0F]);
	}
	early_console_puts("\r\n");
}

/**
 * Print low byte of negated driver-loader result as hexadecimal on the polled
 * early console. Diagnostics may drop characters; no recovery or cleanup
 * occurs here.
 */
static void kernel_driver_manifest_failed(int result)
{
	static const char hex[] = "0123456789ABCDEF";
	unsigned code = (unsigned)(-result) & 0xFFu;

	early_console_puts("drivers: unavailable 0x");
	early_console_putc(hex[(code >> 4) & 0x0Fu]);
	early_console_putc(hex[code & 0x0Fu]);
	early_console_puts("\r\n");
}

/**
 * Resolve the boot path through the selected source.  A corrupt recovery
 * store fails here through the early-console panic path, before any image
 * code is ever executed.
 *
 * Boot order is manifest-ordered; there is no general dependency resolver.
 * Reset has prepared the declared driver CODE and canonical DATA backing.
 * The nucleus initializes the namespace, reads the manifest and asks the
 * loader to register its checked bindings and run startup in that order.
 * Required dependencies must already be installed. The selected system
 * determines the driver set and filesystem publications.
 * Return 0 after complete driver loading, or 1 after printing a loader
 * failure. VFS initialization failure diagnoses and panics without return.
 */
uint8_t kernel_boot_drivers(void)
{
	int result = kos_vfs_invoke(KOS_VFS_POLICY_INIT, 0u);

	if (result != 0) {
		romfs_diagnose(result);
		panic("romfs: corrupt recovery image");
	}
	result = driver_load_all(KOS_DRIVER_MANIFEST_NAME);
	if (result != 0) {
		kernel_driver_manifest_failed(result);
		return 1u;
	}
	return 0;
}

/*
 * --- boot launcher -------------------------------------------
 *
 * The launcher starts the configured boot program - the ROMFS shell in
 * the production images - through its `/system` VFS path via the
 * `process_exec()` path.  `KOS_BOOT_PROGRAM` (the selected
 * system file, systems/<name>.json) selects the program, and
 * `after_exit` selects what happens after a normal exit: `relaunch`
 * starts the same program again, `monitor` ends the run at
 * `/system/monitor.exe`, which is what every acceptance image wants - one
 * run, then a prompt.  Changing either is one build setting plus the EXE
 * in the system's store, with no kernel edit.
 *
 * Every cycle is one line: `boot: <path> exit <n>` for a normal exit and
 * `boot: <path> failed <n>` when the program could not be run at all
 * (missing, refused or faulty).  A failed boot program falls back to the
 * monitor, whose own failure is the controlled halt; a monitor that exits
 * hands the machine back to the boot program.  Both lines go through the
 * console driver when the build has one and on the early console
 * otherwise, like the panic path.
 */

/**
 * Configured boot program and after-exit policy: tools/systemgen.py
 * validates both against the store it wrote and the build writes them
 * into boot_program.h (the SDCC 4.5.0 driver cannot take the ".exe"
 * path through -D).
 */
static const char kernel_boot_program[] = KOS_BOOT_PROGRAM;

/**
 * The one fallback program, fixed by the launcher policy: an image that
 * wants it in the store lists it (tools/systemgen.py checks).
 */
static const char kernel_boot_monitor[] = "/system/monitor.exe";

/**
 * Powers of ten, high to low: the kernel links no arithmetic runtime, so
 * decimal output subtracts instead of dividing.
 */
static const uint16_t kernel_boot_dec_divisors[5] = {
	10000u, 1000u, 100u, 10u, 1u
};

/**
 * Append unsigned value as decimal digits to writable out with room for five
 * bytes, using subtraction to avoid an arithmetic runtime. Return first
 * unwritten byte; no NUL is appended and caller retains buffer ownership.
 */
static char *kernel_boot_put_dec(char *out, uint16_t value)
{
	uint8_t started = 0u;
	uint8_t index;

	for (index = 0u; index < 5u; ++index) {
		uint16_t divisor = kernel_boot_dec_divisors[index];
		uint8_t digit = 0u;

		while (value >= divisor) {
			value = (uint16_t)(value - divisor);
			++digit;
		}
		if (digit != 0u || started != 0u || divisor == 1u) {
			*out++ = (char)('0' + digit);
			started = 1u;
		}
	}
	return out;
}

/**
 * The console driver endpoint, resolved once from the host-built
 * publication the resident loader installed (0 while the store provided
 * none).  There is no runtime class lookup (architecture 5.3).
 */
static uint8_t kernel_console_endpoint;

/**
 * Resolve /console lazily and cache only a nonzero publication endpoint. Zero
 * is retried on later calls. Namespace/driver boot serializes lookup; no
 * bound user handle is allocated.
 */
uint8_t kernel_console_handle(void)
{
	if (kernel_console_endpoint == 0u) {
		char path[] = "/console";
		int endpoint = kos_vfs_invoke(KOS_VFS_POLICY_ENDPOINT, (uint16_t)path);

		if (endpoint > 0) {
			kernel_console_endpoint = (uint8_t)endpoint;
		}
	}
	return kernel_console_endpoint;
}

/**
 * Fill msg for one register-form console request: op, DE = arg, no buffer.
 */
static void kernel_console_msg(struct kos_ipc_msg *msg, uint8_t op, uint16_t arg)
{
	msg->op = op;
	msg->object = 0u;
	msg->de = arg;
	msg->hl = 0u;
	msg->buffer = 0u;
	msg->word = 0u;
}

/**
 * Send one PUTC peer call (DE = ch) to the published console endpoint in
 * handle (an endpoint number, not a process-bound handle). Return the call
 * status unchanged: ENODEV when the endpoint has no channel-call row.
 * Caller serializes nucleus calls. No output acknowledgment beyond the
 * provider result is added.
 */
static int kernel_console_putc(uint8_t handle, uint8_t ch)
{
	struct kos_ipc_msg msg;

	kernel_console_msg(&msg, KCONSOLE_OP_PUTC, ch);
	return kos_ipc_call(handle, &msg);
}

/**
 * Resolve the console endpoint and attempt RESET before launching a program.
 * Return -KOS_ENODEV if absent, otherwise the call status unchanged. A successful
 * provider reset requests clean screen/defaults/input discard; this wrapper
 * does not guarantee those effects after an error, and boot policy
 * intentionally ignores its result.
 */
static int kernel_console_reset(void)
{
	struct kos_ipc_msg msg;
	uint8_t handle = kernel_console_handle();

	if (handle == 0u) {
		return -KOS_ENODEV;
	}
	kernel_console_msg(&msg, KCONSOLE_OP_RESET, 0u);
	return kos_ipc_call(handle, &msg);
}

/**
 * Attempt exactly length bytes from borrowed readable line through the
 * published console endpoint; NUL termination is not required. Return
 * -KOS_ENODEV if absent, first negative PUTC result on failure, or zero after
 * all calls return nonnegative. A failed write may already have emitted a
 * prefix; caller owns any fallback and no rollback occurs.
 */
int kernel_console_write(const char *line, uint16_t length)
{
	uint8_t handle = kernel_console_handle();

	if (handle == 0u) {
		return -KOS_ENODEV;
	}
	while (length != 0u) {
		int result = kernel_console_putc(handle, (uint8_t)*line);

		if (result < 0) {
			return result;
		}
		++line;
		--length;
	}
	return 0;
}

/**
 * Attempt length bytes of borrowed line through console endpoint. line must
 * also be NUL-terminated and readable through that terminator for
 * early-console fallback. On missing endpoint or first negative PUTC result,
 * retry the entire string via early_console_puts, which may drop bytes on
 * timeout. A console prefix already accepted may therefore be repeated on
 * early serial. No status is returned; caller serializes IPC and retains line
 * for the call.
 */
static void kernel_boot_emit(const char *line, uint16_t length)
{
	uint8_t handle = kernel_console_handle();
	uint16_t index;

	if (handle != 0u) {
		for (index = 0u; index < length; ++index) {
			if (kernel_console_putc(handle,
						(uint8_t)line[index]) < 0) {
				break;
			}
		}
		if (index == length) {
			return;
		}
	}
	early_console_puts(line); /* line is always NUL-terminated */
}

/**
 * Build boot status text from borrowed NUL-terminated program and event plus
 * unsigned value, CR/LF and NUL. Caller bounds strings so 6 + strlen(program)
 * + strlen(event) + 5 + 2 + 1 fits the KOS_PATH_MAX+24 local buffer; no
 * runtime bound check is performed. Boot policy supplies configured bounded
 * path and fixed event strings. Emit before stack buffer expires; output
 * failure is handled by kernel_boot_emit fallback, not returned.
 */
static void kernel_boot_line(const char *program, const char *event,
			     uint16_t value)
{
	char line[KOS_PATH_MAX + 24];
	char *out = line;
	const char *scan;

	for (scan = "boot: "; *scan != '\0'; ++scan) {
		*out++ = *scan;
	}
	for (scan = program; *scan != '\0'; ++scan) {
		*out++ = *scan;
	}
	for (scan = event; *scan != '\0'; ++scan) {
		*out++ = *scan;
	}
	out = kernel_boot_put_dec(out, value);
	*out++ = '\r';
	*out++ = '\n';
	*out = '\0';
	kernel_boot_emit(line, (uint16_t)(out - line));
}

/**
 * The controlled halt: the monitor itself could not be started, so no
 * program can report anything again.  Never returns.
 */
static void kernel_boot_halt(void)
{
	__asm__("di");
	for (;;) {
		__asm__("halt");
	}
}

/**
 * Run configured boot program synchronously forever. Ignore console-reset
 * result, report each exit or prepare failure, and fall back to monitor on
 * boot-program failure. Monitor failure halts; monitor exit returns policy to
 * boot program. KOS_BOOT_AFTER_MONITOR selects monitor after normal boot-
 * program exit. One borrowed program pointer is the policy state;
 * process_exec owns each child lifetime.
 *
 * Implementation walkthrough:
 * 1. Begin each launch cycle with ignored console-reset status and fresh local
 * child result.
 * 2. Report prepare failure, select monitor fallback, or halt if fallback itself
 * fails.
 * 3. Report child exit then apply configured relaunch/monitor policy to next
 * cycle.
 */
void kernel_boot_launcher(void)
{
	/*
	 * Which program the next cycle runs is the whole policy state: the
	 * boot program, or the monitor the launcher itself fell back to.
	 */
	const char *program = kernel_boot_program;

	/* Phase 1: Begin each launch cycle with ignored console-reset status and fresh
	 * local child result.
	 */
	for (;;) {
		uint16_t status = 0;
		int result;

		/*
		 * Every start begins on a console reset: a program that
		 * left the display reprogrammed, or input it never read,
		 * must not shape its successor's start.  A machine with no
		 * console driver has nothing to reset and boots as
		 * without a console reset.
		 */
		(void)kernel_console_reset();
		result = process_exec(program, &status);
		/* Phase 2: Report prepare failure, select monitor fallback, or halt if fallback
		 * itself fails.
		 */
		if (result != EXE_EXEC_OK) {
			/*
			 * The program could not be run at all: name it and
			 * fall back to the monitor, where an owner can look
			 * at the store.  The monitor's own failure is the
			 * end of the line.
			 */
			kernel_boot_line(program, " failed ",
					 (uint16_t)(0u - (uint16_t)result));
			if (program != kernel_boot_program) {
				kernel_boot_halt();
			}
			program = kernel_boot_monitor;
			continue;
		}
		/* Phase 3: Report child exit then apply configured relaunch/monitor policy to
		 * next cycle.
		 */
		kernel_boot_line(program, " exit ", status);
		if (program != kernel_boot_program) {
			/* The fallback ran: back to the boot program. */
			program = kernel_boot_program;
		}
#if KOS_BOOT_AFTER_MONITOR
		else {
			/* An acceptance image: one run, then the monitor. */
			program = kernel_boot_monitor;
		}
#endif
	}
}
