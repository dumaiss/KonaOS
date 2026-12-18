/*
 * KonaOS kernel-private IPC interface (kernel/ipc). The substrate itself is
 * fixed-core code: the endpoint table, the call machinery, the descriptor
 * table, the copy resolvers and the IRQ trampoline all execute, and are
 * touched, while prepared driver CODE and DATA are exposed. This header declares only
 * what the service syscall bodies and the fixed assembly primitives
 * expose. Descriptors retain the syscall gate's saved page-zero identity and
 * the caller's current page list, including its open views. Fixed nucleus
 * state remains visible while entries 3-6 are remapped.
 */

#ifndef KONAOS_KERNEL_IPC_IPC_H
#define KONAOS_KERNEL_IPC_IPC_H

#include "kos/ipc.h"
#include "kos/object.h"
#include "kos/types.h"

#include "driver.h"
#include "kernel/ipc/ipc_core.h"

/**
 * Driver endpoint consumed by serialized boot. Binding holds the pinned CODE
 * ID and required canonical DATA apertures. Bulk names an owned extent.
 */
struct ipc_endpoint_record {
	uint8_t class;
	uint8_t instance;
	uint8_t version;
	uint8_t flags;
	uint8_t number;
	uint16_t entry;
	uint16_t binding;
	uint8_t bulk;
	uint16_t bulk_size;
};

/** Install the checked record during boot or return negative errno. */
int8_t ipc_install_endpoint(const struct ipc_endpoint_record *record);

/**
 * Return the MOD_EP_* flags of channel-call endpoint row number, or zero if
 * the row is empty.
 */
uint8_t ipc_endpoint_flags(uint8_t number);

/** Boot-owned resolved dependency numbers. Drivers copy retained numbers. */
extern uint8_t kos_driver_deps[KOS_IPC_DRIVER_MAX_DEPS];

/* The cache is copy-only. The font is eligible for a page-zero span. */
#define IPC_BULK_NONE  0u
#define IPC_BULK_CACHE 1u
#define IPC_BULK_FONT  2u
#define IPC_DATA_PRIMARY   0x0100u
#define IPC_DATA_EXTENSION 0x0200u

/** Validate a prepared driver target and its required DATA apertures. */
uint8_t ipc_driver_binding_valid(uint16_t entry, uint16_t binding);

/**
 * Run optional boot and init entries with their prepared driver views and
 * the caller's stable boot stack. The boot entry runs with IRQs masked.
 * Init borrows the fixed API/dependency bundle and may use its owned extent.
 * Restore views and IFF on return. FFFFh denotes an absent entry.
 */
int ipc_driver_initialize(const struct ipc_endpoint_record *driver,
			  uint16_t boot_entry, uint16_t init_entry);

/*
 * A driver endpoint record whose version byte has this bit set declares a
 * register-ABI handler (kernel/ipc/ipc_call.asm): install also fills its
 * channel-call endpoint row, so channels and peer calls reach it.  A record
 * without the bit keeps only the driver callback row; a channel or peer call
 * naming it is refused with ENODEV at admission.
 */
#define IPC_EP_VERSION_REGISTER 0x80u

#endif /* KONAOS_KERNEL_IPC_IPC_H */
