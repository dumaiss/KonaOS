/*
 * KonaOS kernel-private driver interface (kernel/ipc): endpoint install,
 * driver init and the fixed services behind drivers/include/driver.h.  The
 * channel-call core itself is kernel/ipc/ipc_call.asm (kernel/ipc/
 * ipc_core.h).  Everything here is fixed nucleus code and data, visible
 * while driver CODE and DATA occupy windows 3-6.
 */

#ifndef KONAOS_KERNEL_IPC_IPC_H
#define KONAOS_KERNEL_IPC_IPC_H

#include "kos/ipc.h"
#include "kos/object.h"
#include "kos/types.h"

#include "driver.h"
#include "kernel/ipc/ipc_core.h"

/* Driver windows: CODE pairs and handlers lie in 6000h-9FFFh; hot driver
 * memory (CODE and both DATA windows) in 6000h-DFFFh. */
#define IPC_DRIVER_HOT_BASE 0x6000u
#define IPC_DRIVER_CODE_END 0xA000u
#define IPC_DRIVER_HOT_END  0xE000u

/**
 * One checked MOD endpoint on its way to install: the endpoint fields and
 * the image's binding (CODE view ID | IPC_DATA_* bits) and bulk extent.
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

/**
 * What the nucleus keeps per installed driver endpoint besides its channel-
 * call row: the dependency key (class, instance) and the image's binding
 * and bulk extent, which the owner-scoped services (bulk, IRQ claim, font
 * span) read.  Indexed by endpoint number (1..MOD_MAX_IMAGES).
 */
struct ipc_ep_meta {
	uint8_t class;
	uint8_t instance;
	uint8_t bulk;
	uint16_t binding;
	uint16_t bulk_size;
};

/* Endpoint numbers are 1..12 (MOD_MAX_IMAGES); row 0 is never installed. */
#define IPC_EP_META_ROWS 13u
extern struct ipc_ep_meta ipc_ep_meta[IPC_EP_META_ROWS];

/**
 * Install a checked register-ABI endpoint during boot: fill its metadata and
 * publish its channel-call endpoint row.  Returns 0, -ENOSPC for a number
 * out of range or already installed, -EINVAL for a record without
 * MOD_EP_REGISTER, an invalid entry or binding, or an unbacked bulk extent.
 */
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
 * Run an image's optional boot and init entries with its CODE pair and
 * declared DATA pages mapped at windows 3-6 (through the comparing writers)
 * on the caller's stable boot stack; number is one of the image's installed
 * endpoints, which owns the bulk, IRQ and font services meanwhile.  The boot
 * entry runs with IRQs masked; init receives the fixed API/dependency
 * bundle.  Windows 3-6 and IFF are restored on return.  FFFFh denotes an
 * absent entry.  Returns 0, -EIO for an init that refused.
 */
int ipc_driver_initialize(uint8_t number, uint16_t boot_entry,
			  uint16_t init_entry);

#endif /* KONAOS_KERNEL_IPC_IPC_H */
