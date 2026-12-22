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
 * invitation for this call. NULL or version zero sends an empty record,
 * including when forwarding a received non-invitation. The outbox is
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

#define KOS_EXEC_PAUSE 1u

/**
 * Launch at most once under the foreground, mapping and custody rules of
 * kos_exec_status. No flush or invitation. A pause asks a rebuilt console
 * owner to retain its local output until Space then period at first close
 * or exit. It cannot force a nonparticipant to wait. See console_close.
 * @param[in] path Borrowed NUL-terminated path of 1..127 bytes.
 * @param[in] args Optional borrowed raw tail of 0..123 bytes plus NUL.
 * @param[out] status Required private word. Set only if the child ran.
 * @param[in] flags Zero (ordinary launch) or KOS_EXEC_PAUSE.
 * @return Zero with all 16 status bits, or a negative refusal with status
 * unchanged. Invalid flags, lengths or required NULL arguments give
 * -KOS_EINVAL. The outbox is cleared on every return.
 */
int kos_exec_options(const char *path, const char *args, uint16_t *status,
                     uint8_t flags);

/**
 * Execute a native image inside a byte extent of one file. The path and tail
 * follow kos_exec_status. The nonempty extent starts at base, and its
 * exclusive end must fit the file and the signed 32-bit seek range.
 * Caller finishes output and yields custody before calling. A nonzero-version
 * invitation and KOS_EXEC_PAUSE are mutually exclusive. NULL and version-zero
 * invitations are absent. Zero flags selects ordinary launch. The outbox
 * is cleared on every return. The caller provides a valid writable status
 * word. Return zero with all 16 status bits on completion, or negative errno
 * with status unchanged. Foreground only. Borrowed pointers must remain
 * accessible in the caller's mapping for this synchronous call.
 */
int kos_exec_extent(const char *path, const char *args, uint32_t base,
		    uint32_t length, uint16_t *status,
		    const struct kos_invitation *invitation, uint8_t flags);

/**
 * Copy the canonical source path of this process, independently of its CWD.
 * Return its length excluding NUL. Supply room for length plus NUL, up to
 * KOS_PATH_MAX bytes. The current working mapping must provide writable
 * backing for the output. Errors leave the buffer unchanged. ENOENT means
 * this process has no file origin. A later open can fail if media or the
 * file changed. The path alone does not identify a same-path replacement.
 */
int kos_exec_origin(char *buffer, uint16_t capacity);

/**
 * Consume the received invitation once into writable private storage.
 * Returns zero for any non-invitation, including a pause request, or the
 * received version. Even version zero consumes all bytes. The client must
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
