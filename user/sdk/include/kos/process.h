/**
 * process.h: SDK implementation/contracts. Public declarations own
 * caller-facing behavior; definitions document local state and ordering.
 */

#ifndef KOS_SDK_PROCESS_H
#define KOS_SDK_PROCESS_H

#include "kos/types.h"
#include "kos/process.h"
#include "kos/syscall.h"

/* Largest argv crt0 stores. */
#define KOS_ARGV_MAX 16

/**
 * Return the borrowed startup-block pointer saved by crt0; NULL before
 * startup. Page-zero bytes can be overwritten by crossings; crt0 parses its
 * own tail copy.
 */
struct kos_startup *startup(void);

/**
 * Compact writable NUL-terminated tail in place and store the first max word
 * pointers in writable argv. Return the TOTAL word count, even above max, with
 * no argv NULL sentinel. NULL inputs or max<=0 return0 without mutation.
 * Space/tab separate plain words; quoted and adjacent runs join, empty quotes
 * count. Unclosed quotes extend to end. Plain backslash quotes any following
 * byte, retaining a trailing backslash; double quotes escape only
 * quote/backslash; single quotes are literal. Pointers borrow the modified
 * tail for its lifetime.
 */
int splitargs(char *tail, char **argv, int max);

/**
 * Cache one timer bind/type probe as halt-capable or never-halt; unbind errors
 * ignored. When capable call kos_idle_halt, which returns immediately with
 * interrupts masked. Probe does not establish perpetual timer liveness; halted
 * wait depends on a future maskable IRQ.
 */
void idle(void);

/**
 * When fast counter nonzero, decrement once per call and invoke idle once;
 * otherwise invoke idle16times. Time depends on actual wake sources and idle
 * capability. Shared pacing does not guarantee input retention.
 */
void idle_input(void);
/**
 * Set singleton fast-call budget to156 for later idle_input calls; does not
 * inspect timer or drain input.
 */
void idle_input_ready(void);

/**
 * Private expectation supplied by the synchronous launcher. Copy these
 * fields by value. Never populate them by reading the publication being
 * checked. Sequence identifies a request, including its matching reply.
 * Epoch identifies the VIDEO generation when VIDEO is in use. The input
 * and output fields carry KOS_TYPE_* values, zero for absent channels.
 * Version zero means no invitation. No field conveys access rights.
 */
struct kos_invitation {
	uint8_t version;
	uint8_t publisher_pid;
	uint8_t publisher_page;
	uint8_t reserved; /* zero */
	uint16_t session;
	uint16_t sequence;
	uint16_t epoch;
	uint8_t input;
	uint8_t output;
};
#define KOS_INVITATION_VERSION 1u
#if defined(__SDCC)
_Static_assert(sizeof(struct kos_invitation) == KOS_EXEC_BYTES, "invitation extent");
#endif

/**
 * Low-level EXEC after the caller has finished output and yielded custody.
 * Same path, tail and status rules as run. No flush or policy. Borrow the
 * invitation for this call, or pass NULL for no invitation. The outbox is
 * cleared before returning even on refusal. Foreground only, no reentry.
 */
int kos_exec_launch(const char *path, const char *args,
		    const struct kos_invitation *invitation);

/**
 * Launch synchronously after the caller finishes output and yields custody.
 * No flush, terminal handoff or invitation. Foreground only, no reentry or
 * event handler. Borrow readable, NUL-terminated inputs and writable private
 * output in the caller's mapping for this call only.
 * @param[in] path Required executable path of 1..127 bytes.
 * @param[in] args Optional raw tail of at most 123 bytes. NULL means empty.
 * @param[out] status Required. Written only if the child ran, with all
 * 16 bits of its exit value, including values that resemble errors.
 * @return Zero on completion. On refusal, a negative error with output
 * unchanged. NULL path or output, empty path or bad length give -KOS_EINVAL.
 */
int kos_exec_status(const char *path, const char *args, uint16_t *status);

/**
 * Consume the received invitation once into writable private storage.
 * Returns zero for an empty inbox or the received version. The client must
 * validate all fields and the actual live routes before using shared state.
 * Never call concurrently or from an event handler.
 */
unsigned char kos_exec_take(struct kos_invitation *invitation);

/**
 * Validate path1..127 and optional raw tail<=123, else EINVAL. Attempt console
 * flush ignoring failure, then stage EXEC through shared low scratch. Return
 * signed16 representation of child exit status or negative error. Child runs
 * synchronously; do not infer console delivery from the ignored flush.
 */
int run(const char *path, const char *args);

/**
 * Request IOC reset through nucleus. Return negative ENODEV if absent, EBUSY
 * while RT-owned, or EIO when a reset attempt returns regardless of provider
 * result. Successful controller reset does not return. No local ROM jump or
 * universal quiesce guarantee.
 */
int reboot(void);

#endif /* KOS_SDK_PROCESS_H */
