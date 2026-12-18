/**
 * Channel-call ABI (kernel/ipc/ipc_call.asm, DESIGN §1.2).
 *
 * A client calls with RST 20h: A = channel handle, B = operation, DE and HL
 * = two argument words, IX = buffer address and IY = buffer word (0 = no
 * buffer).  The provider replies HL = signed result (negative = -errno from
 * the provider) and DE, BC = two reply words, carry clear; a structural
 * refusal that never reached the provider returns carry set with A = errno
 * (EINVAL, ENODEV, EBUSY, ENOSPC).  The client's IX, IY, SP, mapping and IFF
 * are preserved.  The provider side (registers at handler entry, the request
 * token and the copy services) is drivers/include/driver.h.
 *
 * The RST 30h CALL selector, struct kos_ipc_frame and struct
 * kos_ipc_call_args below are the retired frame path: no nucleus code serves
 * them any longer.  They stay only until the SDK's conversion to the channel
 * call (IPCS-P5) and are not part of the register ABI.
 */

#ifndef KOS_IPC_H
#define KOS_IPC_H

#include "kos/types.h"

/* ---- the buffer word (IY) ------------------------------------------------
 * Bits 0-12: length 1-4096.  Bit 13: forward (a provider names a sub-range
 * of its own request; refused from a user).  Bits 14-15: direction. */
#define KOS_IPC_BUF_MAX         0x1000u
#define KOS_IPC_BUF_LENGTH_MASK 0x1FFFu
#define KOS_IPC_BUF_FORWARD     0x2000u
#define KOS_IPC_DIR_IN          1u /* the provider reads the buffer   */
#define KOS_IPC_DIR_OUT         2u /* the provider writes it          */
#define KOS_IPC_DIR_INOUT       3u
#define KOS_IPC_BUF_WORD(dir, length) \
	((uint16_t)(((uint16_t)(dir) << 14) | (uint16_t)(length)))

/* Caller identity (A at provider entry): a user's pid, or this bit | the
 * calling endpoint for a provider's peer call, or this bit alone for the
 * nucleus. */
#define KOS_IPC_CALLER_PROVIDER 0x80u

/* ---- retired frame path: SDK only, until IPCS-P5 ------------------------ */

/**
 * RST30 selector for call; syscall input/output blocks and
 * carry/primary-result rules are documented in this header. This is the current selector; it allocates no storage.
 */
#define KOS_SYSCALL_CALL   0x07u

/* The request/reply frame: fixed size, copied at every crossing. */
#define KOS_IPC_FRAME_SIZE   32u
#define KOS_IPC_PAYLOAD_SIZE 24u

/* Nesting limit: calls deep (application -> VFS -> IOC-FAT -> IOC and the
 * loader's upcall chain).  A deeper call is refused with KOS_ENOSPC. */
#define KOS_IPC_MAX_NESTING 4u

/* Descriptor ids are small integers assigned by the nucleus; the frame
 * carries KOS_IPC_DESC_NONE when the call named no buffer. */
#define KOS_IPC_DESC_NONE 0xFFu

/* Largest caller buffer the nucleus captures (one bounded cluster). */
#define KOS_IPC_DESC_MAX 4096u

/* Buffer descriptor directions. */
#define KOS_IPC_DESC_IN  0u /* caller writes, driver reads (copy_in)  */
#define KOS_IPC_DESC_OUT 1u /* driver writes, caller reads (copy_out) */

/**
 * Fixed32-byte request/reply envelope: op/flags/desc/arg0/arg1,24 payload
 * bytes, signed status at offset30. Caller owns request copy, nucleus captures
 * descriptor identity for synchronous lifetime. Completed endpoint writes
 * status; early refusal may leave incoming status unchanged. The six-byte
 * prefix plus24 payload plus2status is32, not8+24. SDCC layout is
 * packed without inserted field padding; multibyte fields are little-endian.
 * Size/offset assertions pin the layout where present. This record owns no
 * allocation.
 */
struct kos_ipc_frame {
	uint8_t op;                        /* protocol operation number  */
	uint8_t flags;                     /* protocol flags             */
	uint8_t desc;                      /* nucleus descriptor id      */
	uint8_t arg0;                      /* protocol word 0            */
	uint16_t arg1;                     /* protocol word 1            */
	uint8_t payload[KOS_IPC_PAYLOAD_SIZE]; /* inline payload words   */
	int16_t status;                    /* call status, filled by the nucleus */
};

/**
 * Forty-four-byte low-window CALL block:10-byte wrapper prefix,32-byte frame
 * and DISTINCT signed status at42. frame.status at30 within frame is
 * separately written on completed endpoint invocation. Carry-clear signed
 * primary result can be negative and early refusals can leave either stored
 * status unchanged. SDK serializes this global block. SDCC layout is
 * packed without inserted field padding; multibyte fields are little-endian.
 * Size/offset assertions pin the layout where present. This record owns no
 * allocation.
 */
struct kos_ipc_call_args {
	uint8_t handle;
	uint8_t op;
	uint8_t flags;
	uint8_t frame_length;
	uint16_t buffer;
	uint16_t length;
	uint8_t direction;
	uint8_t reserved;
	struct kos_ipc_frame frame;
	int16_t status;
};

#if defined(__SDCC)
_Static_assert(sizeof(struct kos_ipc_frame) == KOS_IPC_FRAME_SIZE,
	       "the IPC frame is fixed at 32 bytes");
_Static_assert(__builtin_offsetof(struct kos_ipc_frame, payload) == 6,
	       "IPC frame payload must follow the header words");
_Static_assert(__builtin_offsetof(struct kos_ipc_frame, status) == 30,
	       "IPC frame status must be the last field");
_Static_assert(sizeof(struct kos_ipc_call_args) == 44,
	       "IPC call argument block must be 44 packed bytes");
_Static_assert(__builtin_offsetof(struct kos_ipc_call_args, frame) == 10,
	       "IPC call frame offset");
_Static_assert(__builtin_offsetof(struct kos_ipc_call_args, status) == 42,
	       "IPC call status offset");
#endif

#endif /* KOS_IPC_H */
