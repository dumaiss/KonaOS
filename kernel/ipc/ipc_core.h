/*
 * C view of the channel-call core (kernel/ipc/ipc_call.asm).
 *
 * The register ABI is defined by the core and its include
 * (kernel/ipc/ipc_call.inc).  The table layouts, limits and message
 * offsets have one source, kernel/ipc/ipc_layout.h, which the build also
 * turns into the core's assembler equates; this header declares the C
 * structures over them (checked field by field below) for the code that
 * fills the tables (bind, release, endpoint install) and the SDCC adapters.
 *
 * Channel row rules (ipc_call.inc): tag = generation (1-7) << 5 | row, so
 * no handle below 20h is ever issued; a free row has owner IPC_CH_FREE and
 * keeps its tag; bind takes the next generation and moves the allocation
 * cursor past the row it binds.
 */
#ifndef KONAOS_IPC_CORE_H
#define KONAOS_IPC_CORE_H

#include "kos/types.h"
#include "driver.h"
#include "kernel/ipc/ipc_layout.h"

#define IPC_BUF_WORD(dir, length) ((uint16_t)(((uint16_t)(dir) << 14) | (length)))

/** One channel row (4 bytes). */
struct ipc_chan_row {
	uint8_t tag;      /* generation << 5 | row                      */
	uint8_t owner;    /* pid, or IPC_CH_FREE                        */
	uint8_t endpoint; /* bits 0-3 endpoint; IPC_CH_EXCLUSIVE        */
	uint8_t object;   /* the provider's instance                    */
};

/** One endpoint row (8 bytes); code3 = 0 marks an empty row. */
struct ipc_ep_row {
	uint8_t code3, code4;  /* CODE pair mapped at windows 3-4        */
	uint8_t data5, data6;  /* DATA pages at windows 5-6, 0 = none    */
	uint16_t entry;        /* register-ABI handler                   */
	uint8_t flags;         /* MOD_EP_* (bit 0 reentrant)             */
	uint8_t busy;          /* active requests                        */
};

extern struct ipc_ep_row ipc_ep[IPC_EP_ROWS];
extern struct ipc_chan_row ipc_chan[IPC_CH_ROWS];

/** A prepared slot image for kos_ipc_call_pages (7 bytes). */
struct ipc_slot_image {
	uint16_t addr;   /* the provider sees this address range     */
	uint16_t length; /* 1-4096                                    */
	uint8_t dir;     /* IPC_DIR_*                                 */
	uint8_t page0;   /* physical page behind addr's logical page  */
	uint8_t page1;   /* physical page behind the next one         */
};

/* struct kos_ipc_msg, the register message of one peer call and its reply
 * words, is drivers/include/driver.h's: drivers and the nucleus share it.
 * Its offsets are checked against ipc_layout.h below. */

/** The endpoint row of each live request (ipc_owner[depth - 1] runs now). */
extern uint8_t ipc_owner[IPC_MAX_DEPTH];
/** Live requests: 0 while no provider runs. */
extern uint8_t ipc_depth;

#if defined(__SDCC)
#define IPC_AT(type, field, at) \
	_Static_assert(__builtin_offsetof(struct type, field) == (at), #type "." #field)
_Static_assert(sizeof(struct ipc_chan_row) == IPC_CH_SIZE, "channel row size");
IPC_AT(ipc_chan_row, tag, IPC_CH_TAG);
IPC_AT(ipc_chan_row, owner, IPC_CH_OWNER);
IPC_AT(ipc_chan_row, endpoint, IPC_CH_ENDPOINT);
IPC_AT(ipc_chan_row, object, IPC_CH_OBJECT);
_Static_assert(sizeof(struct ipc_ep_row) == IPC_EP_SIZE, "endpoint row size");
IPC_AT(ipc_ep_row, code3, IPC_EP_CODE3);
IPC_AT(ipc_ep_row, code4, IPC_EP_CODE4);
IPC_AT(ipc_ep_row, data5, IPC_EP_DATA5);
IPC_AT(ipc_ep_row, data6, IPC_EP_DATA6);
IPC_AT(ipc_ep_row, entry, IPC_EP_ENTRY);
IPC_AT(ipc_ep_row, flags, IPC_EP_FLAGS);
IPC_AT(ipc_ep_row, busy, IPC_EP_BUSY);
_Static_assert(sizeof(struct ipc_slot_image) == IPC_SLOT_IMAGE, "slot image size");
IPC_AT(ipc_slot_image, addr, IPC_SLOT_ADDR);
IPC_AT(ipc_slot_image, length, IPC_SLOT_LENGTH);
IPC_AT(ipc_slot_image, dir, IPC_SLOT_DIR);
IPC_AT(ipc_slot_image, page0, IPC_SLOT_PAGE0);
IPC_AT(ipc_slot_image, page1, IPC_SLOT_PAGE1);
_Static_assert(sizeof(struct kos_ipc_msg) == IPC_MSG_SIZE, "message size");
IPC_AT(kos_ipc_msg, op, IPC_MSG_OP);
IPC_AT(kos_ipc_msg, object, IPC_MSG_OBJECT);
IPC_AT(kos_ipc_msg, de, IPC_MSG_DE);
IPC_AT(kos_ipc_msg, hl, IPC_MSG_HL);
IPC_AT(kos_ipc_msg, buffer, IPC_MSG_BUFFER);
IPC_AT(kos_ipc_msg, word, IPC_MSG_WORD);
IPC_AT(kos_ipc_msg, reply_de, IPC_MSG_REPLY_DE);
IPC_AT(kos_ipc_msg, reply_bc, IPC_MSG_REPLY_BC);
_Static_assert(IPC_DIR_IN == KOS_IPC_DIR_IN && IPC_DIR_OUT == KOS_IPC_DIR_OUT &&
	       IPC_DIR_INOUT == KOS_IPC_DIR_INOUT && IPC_BUF_MAX == KOS_IPC_BUF_MAX &&
	       IPC_BUF_LENGTH_MASK == KOS_IPC_BUF_LENGTH_MASK &&
	       IPC_CALLER_PROVIDER == KOS_IPC_CALLER_PROVIDER,
	       "abi/kos/ipc.h buffer word and caller identity match ipc_layout.h");
#undef IPC_AT
#endif

/* kos_ipc_call (the SDCC adapter for kos_ipc_peer) is declared in
 * drivers/include/driver.h; nucleus callers use it too.  Not from the
 * driver stack at depth 0. */

/**
 * As kos_ipc_call through kos_ipc_nucleus: msg->buffer points at a struct
 * ipc_slot_image naming physical pages and msg->word describes it.  Depth
 * 0 only (nucleus code, not a provider).
 */
int16_t kos_ipc_call_pages(uint8_t endpoint, struct kos_ipc_msg *msg);

/**
 * Provider copy for the request identified by token: dir IPC_DIR_IN moves
 * length bytes at offset of the caller's buffer to provider, IPC_DIR_OUT
 * the reverse.  Returns length, or -errno (EINVAL, EBUSY).
 */
int16_t kos_copy(uint8_t dir, uint16_t provider, uint16_t offset,
		 uint16_t length, uint16_t token);

/**
 * The descriptor slot (first IPC_SLOT_IMAGE bytes: struct ipc_slot_image)
 * of the running provider's own live request named by token, or 0.
 */
const struct ipc_slot_image *ipc_request_slot(uint16_t token);

/** Map system window 5 (A000h) to page through the comparing writer. */
void kos_map_data5(uint8_t page);
/** Map system window 6 (C000h) to page through the comparing writer. */
void kos_map_data6(uint8_t page);

/** Empty the endpoint and channel tables (boot, before any install). */
void ipc_core_init(void);

/**
 * Map system windows 3-4 to pages (low byte window 3, high byte window 4)
 * through the comparing CODE-pair writer: restores a pair saved from the
 * system mirror. System bank, nucleus caller.
 */
void kos_map_code(uint16_t pages);

#endif
