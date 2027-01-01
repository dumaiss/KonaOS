/**
 * ipc.h: the SDK's channel call and the object/namespace wrappers.
 *
 * A program reaches a driver or file provider through a channel: `bind`
 * returns a handle, `kos_call` sends one message on it with RST 20h (the
 * register ABI of the ABI header of the same name), and `unbind` or exit
 * releases it.  The typed wrappers (console, files, devices) are thin
 * layers over `kos_call`; a program needs it directly only for a protocol
 * operation the SDK does not wrap.
 */

#ifndef KOS_SDK_IPC_H
#define KOS_SDK_IPC_H

#include "kos/types.h"
#include "kos/object.h"
#include "kos/protocol.h"
/* The buffer word, its directions and the caller-identity values live in
 * the ABI header of the same name (the ABI's kos/ipc.h): this SDK header
 * only adds the client side, so it includes it. */
#include "kos/ipc.h"

/**
 * One channel-call message, owned by the caller for the length of one
 * `kos_call`.
 *
 * The input fields become the call's registers: `op` is B, `de` and `hl`
 * the two argument words, `buffer` IX and `word` IY.  `word` is 0 for a
 * call without a buffer, else KOS_IPC_BUF_WORD(direction, length) with a
 * length of 1..KOS_IPC_BUF_MAX and the buffer wholly inside 0100h..DFFFh;
 * the provider reads (IN) or writes (OUT) the buffer only during the call.
 * `kos_call` writes the output fields: `refused` is 1 when the nucleus
 * refused the call before it reached the provider (carry set), else 0;
 * `reply_de` and `reply_bc` are the provider's two reply words, written
 * only when the call was not refused.  The record may live on the stack.
 * Packed, little-endian; the field order is the adapter's (ipcgate.asm).
 */
struct kos_msg {
	uint8_t  op;       /* in: the protocol operation (B)               */
	uint8_t  refused;  /* out: 1 = structural refusal, 0 = replied     */
	uint16_t de;       /* in: argument word (DE)                       */
	uint16_t hl;       /* in: argument word (HL)                       */
	void    *buffer;   /* in: the buffer (IX); ignored when word is 0  */
	uint16_t word;     /* in: the buffer word (IY), 0 = no buffer      */
	uint16_t reply_de; /* out: reply word (DE)                         */
	uint16_t reply_bc; /* out: reply word (BC)                         */
};

#if defined(__SDCC)
_Static_assert(sizeof(struct kos_msg) == 14, "kos_msg is 14 packed bytes");
_Static_assert(__builtin_offsetof(struct kos_msg, reply_de) == 10,
	       "kos_msg reply words follow the buffer word");
#endif

/**
 * Send one message on a channel and wait for the reply (RST 20h).
 *
 * @param handle a channel from `bind`, or a standard channel from the
 *        startup block (KOS_STARTUP_STDOUT, KOS_STARTUP_STDIN).
 * @param msg the message; must be nonnull.  Its output fields are written
 *        as `struct kos_msg` describes.
 * @return the provider's signed result (HL; negative = -errno for a failed
 *         operation, with `msg->refused` 0), or -errno with `msg->refused`
 *         1 when the nucleus refused the call: KOS_EINVAL (a handle that is
 *         not the caller's live channel, or a bad buffer word or extent),
 *         KOS_ENODEV (the provider is absent), KOS_EBUSY (not accepted now;
 *         nothing happened and a retry is safe) or KOS_ENOSPC (the call
 *         chain is too deep).  A refused call reached no provider.
 *
 * Synchronous: the provider has finished with the buffer when this
 * returns.  The caller's IX and IY survive.  Reentrant: no SDK state is
 * shared between calls, so an event handler may call while the
 * foreground's call is not in progress.
 */
int kos_call(unsigned char handle, struct kos_msg *msg);

/* --- object and namespace wrappers -------------------------------------
 *
 * The handle `kos_call` names is a *process-owned channel* produced by
 * `bind`, never an endpoint number: endpoint numbers stay nucleus-internal,
 * and one channel names one bound instance of one provider.  The two
 * standard console channels are created at process start and reported in
 * the startup block (KOS_STARTUP_STDOUT, KOS_STARTUP_STDIN), so a program
 * that only talks to the console never calls `bind`.
 */

/**
 * Validate borrowed path1..127, stage shared BIND block and return handle or
 * negative error. On success copy resolved type only when the optional type
 * pointer is nonnull. Caller owns resulting handle until unbind/exit.
 */
int bind(const char *path, unsigned int flags, unsigned char *type);

/**
 * Operate on an owned live channel without resolving a path. Serialized,
 * uses the low BIND scratch. Invalid tags, kinds or operations give -EINVAL.
 * KOS_CHANNEL_TYPE returns a KOS_TYPE_* value without provider traffic.
 * KOS_MOUSE_NOTIFY_ON and KOS_MOUSE_NOTIFY_OFF select or drop one
 * ordinary mouse tag. See mouse_notify for ownership and errors.
 * KOS_VIDEO_GUARD takes an ordinary VIDEO row and returns an unpublished
 * lifetime tag for unbind or exit. Duplicate gives -EBUSY, full table
 * -EMFILE. It grants neither drawing nor event rights.
 * KOS_VIDEO_YIELD requires the exclusive VIDEO tag and a live guard.
 * Stop drawing and finish all CPU transfers first. Do not subscribe to
 * frame events. Zero preserves pixels. KOS_YIELD_LOST reports failed
 * preservation. Both consume the drawing tag. A negative refusal leaves
 * any live tag untouched. Check the provider epoch after reacquisition.
 */
int channel_control(unsigned char handle, unsigned char operation);

/**
 * Stage8-bit handle in shared low-data block and return raw carried error or0.
 * Provider release errors are not propagated by nucleus teardown; do not
 * equate release attempt with acknowledged hardware restoration.
 */
int unbind(unsigned char handle);

/**
 * Validate path1..127, invoke shared CHDIR block and return0 or negative
 * carried errno. Nucleus/provider resolves canonical CWD; path borrowed only
 * for call.
 */
int chdir(const char *path);
/**
 * Require writable nonnull buffer with length>0; return copied canonical CWD
 * length excluding NUL or negative syscall result. Kernel checks capacity;
 * shared marshaling is serialized.
 */
int getcwd(char *buffer, unsigned int length);

/**
 * Require nonnull cookie/out, max_entries>0 and valid path. Buffer must hold
 * max_entries records and multiplication by record size must fit target
 * unsigned int; wrapper has no overflow check. On success update cookie and
 * return block count, otherwise return error. Partial output may remain on
 * refusal.
 */
int list(const char *path, unsigned int *cookie,
		struct kos_ns_entry *out, unsigned int max_entries);

#endif /* KOS_SDK_IPC_H */
