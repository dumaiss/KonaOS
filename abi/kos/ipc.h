/**
 * Channel-call ABI (kernel/ipc/ipc_call.asm, DESIGN §1.2).
 *
 * Channel numbers are private to the calling process. Bits 5..7 hold
 * generation 1..7 and bits 0..4 select row 0..15. Other rows are invalid.
 * A matching number in a child selects only that child's local binding.
 * Forget handles after release because generations wrap.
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
 * RST 30h has no call selector: 07h is unassigned (ENOSYS).  The SDK's
 * typed entry is kos_call (the SDK's kos/ipc.h).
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

#endif /* KOS_IPC_H */
