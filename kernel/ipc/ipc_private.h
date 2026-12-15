/* Private IPC metadata. Public endpoint capacity is unchanged; fixed dispatch
 * and movable install policy share exactly one retained backing allocation. */
#ifndef KONAOS_IPC_PRIVATE_H
#define KONAOS_IPC_PRIVATE_H
#include "kernel/ipc/ipc.h"
#define IPC_ENDPOINT_MAX 12u
#define IPC_NUCLEUS_SLOTS 4u
#define IPC_DRIVER_HOT_BASE 0x6000u
#define IPC_DRIVER_CODE_END 0xA000u
#define IPC_DRIVER_HOT_END 0xE000u
#define IPC_DESC_MAX 4u

/**
 * Private captured buffer record: direction, capture depth, caller page-zero
 * identity, address/length and borrowed page list. ipc_desc_live controls
 * validity; no pointer survives outer release.
 */
struct ipc_desc {
	uint8_t dir;    /* KOS_IPC_DESC_IN / _OUT */
	uint8_t depth;  /* call level the descriptor belongs to */
	uint8_t latch;  /* caller execution latch (bank and page) */
	uint16_t addr;
	uint16_t length;
	const uint8_t *map; /* the pages the address resolves through, or 0
			     * for a nucleus address (fixed or common) */
};

extern struct ipc_desc ipc_descs[IPC_DESC_MAX];
extern uint8_t ipc_desc_live;
extern uint8_t ipc_call_depth;

/** Stable foreground IPC capture inputs for the prepared service CODE group. */
struct ipc_capture_request {
	uint16_t addr;
	uint16_t length;
	uint8_t dir;
};

struct ipc_endpoint {
	uint16_t dispatch; /* logical entry in the owner's CODE view */
	uint8_t class;
	uint8_t instance;
	uint8_t flags;
	uint8_t version;
	uint8_t number;    /* host-assigned endpoint number (1..N) */
	uint8_t busy;
	uint16_t binding;
	uint8_t bulk;
	uint16_t bulk_size;
};
extern struct ipc_endpoint endpoints[IPC_ENDPOINT_MAX];
extern uint8_t endpoint_count;
/** One-based host slots published during boot and read by fixed lookup. */
extern uint8_t ipc_host_slot[IPC_ENDPOINT_MAX + 1u];
/** One-based built-in endpoint slots with the same boot ownership. */
extern uint8_t ipc_nucleus_slot[IPC_NUCLEUS_SLOTS];
struct ipc_endpoint *endpoint_for(uint8_t handle);
/** Captured FILE call carried on a stable foreground stack. */
struct ipc_file_call {
	struct ipc_endpoint *endpoint;
	struct kos_ipc_frame *frame;
	uint8_t handle;
	uint8_t object;
};

/** Publish FILE ownership after native VFS admission. */
void ipc_file_enter(struct ipc_endpoint *endpoint);
/** Retire FILE ownership and publish the admitted status. */
int16_t ipc_file_leave(struct ipc_endpoint *endpoint, struct kos_ipc_frame *frame,
		       int16_t result);
#endif
