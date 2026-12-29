/**
 * process.h: SDK implementation/contracts. Public declarations own
 * caller-facing behavior; definitions document local state and ordering.
 */

#ifndef KOS_SDK_PROCESS_H
#define KOS_SDK_PROCESS_H

#include "kos/types.h"
#include "kos/process.h"
#include "kos/syscall.h"

/** Start a native executable. On success store a collectable child identity.
 * No route flags means no standard channels. FOREGROUND duplicates the
 * caller's quiesced routes. HANDLES uses compatible independent output and
 * input, zero for either omission. A read-only /system FILE may be input
 * only. A loan returns the same open cursor. Never give an invitation to an
 * asynchronous worker. Return zero or negative errno without publishing a
 * child on failure. KOS_EABI means rebuild with the matching SDK.
 * The level is inherited unless explicitly selected. The admitted child
 * finishes loading during its own turns. Keep the executable or containing
 * APP unchanged throughout starting. Loading retains an open FILE. */
int kos_start(const char *path, const char *args, uint8_t flags,
              uint8_t output, uint8_t input, struct kos_pid *id);
/** As kos_start, for a native image inside a byte extent of one file, such
 * as the range that app_resolve reports. Bounds follow kos_exec_extent.
 * Pass the same flags as kos_start; the extent option is implied. */
int kos_start_extent(const char *path, const char *args, uint32_t base,
                     uint32_t length, uint8_t flags, uint8_t output,
                     uint8_t input, struct kos_pid *id);
/** Wait or poll a direct child and consume all 16 status bits exactly once.
 * A poll returns -KOS_EAGAIN while running, -KOS_EHELD for an exclusive
 * parent's unadmitted child. A late load failure consumes the result with
 * -KOS_ELOAD. All errors leave status unchanged. A second collection
 * attempt reports -KOS_ESTALE. */
int kos_wait(const struct kos_pid *child, uint8_t poll, uint16_t *status);
/** End a program and every living program below it. Zero means that they
 * are marked: each one exits with KOS_STATUS_KILLED at its next turn and its
 * parent collects that status as usual. The ordinary exit releases all
 * resources. Unwritten stdio buffers are lost and no handler runs again.
 * Return -KOS_ESTALE if the program has ended, -KOS_EHELD if it was never
 * admitted, -KOS_EBUSY if it belongs to the active exclusive chain or
 * contains it, and -KOS_ENOTSUP for the root. */
int kos_kill(const struct kos_pid *id);
/** Get this program's own identity, for example to publish it in shared
 * memory so that others can notify it. */
int kos_self(struct kos_pid *id);
/** Return one while this program exists, including while it loads, and zero
 * once it has ended, even if its status is not collected yet. A later
 * program in the same slot is a different one. -KOS_EINVAL for a bad slot. */
int kos_alive(const struct kos_pid *id);
/** Tell another program to look. Set any of its four KOS_EV_USER bits,
 * whose meaning it defines. Bits stay set until it selects them, and
 * setting one again adds nothing, so put the messages in shared memory and
 * publish them first. This does not end the token waits below. Return zero,
 * -KOS_EINVAL for other bits or none, -KOS_ESTALE if the program ended. */
int kos_notify(const struct kos_pid *id, uint8_t bits);
/** Sleep until one of the selected KOS_EV_* reasons exists. Return and clear
 * all of them together. No token is needed, since reasons are latched.
 * INPUT is a hint that can precede an empty read. Input is a keyboard
 * channel tag or zero for standard input. KOS_WAIT_WITH_POINTER adds the
 * selected mouse as for kos_wait_pointer. CHILD can remain from a child
 * already collected. DEATH says that some program ended, related or not:
 * check each identity you know with kos_alive. KOS_POLL looks once and can
 * return zero. From 1 to KOS_TICKS_MAX ticks of 6.4 ms, the wait also ends
 * with KOS_EV_TIMEOUT, which cannot be selected. An empty selection with a
 * limit is a plain sleep. KOS_FOREVER sleeps without a limit. The limit
 * stands still while an exclusive program has parked this one.
 * A device callback does not end this wait: use the token waits for a flag
 * set by a handler. With INPUT the call needs enabled interrupts and no
 * active handler, else -KOS_EBUSY. Check input that the SDK already
 * buffered, such as key_pending(), before the call. */
int kos_wait_any(uint8_t input, uint8_t mask, uint16_t ticks, uint8_t flags);
/** Read a durable notification sequence before checking input and jobs.
 * Pass the unchanged token to KOS_WAIT_INPUT or KOS_WAIT_SIGNAL to arm.
 * WATCH_KEYS observes KEYS and POINTER. WATCH_EVENTS observes EVENTS.
 * For KEYS or POINTER set slot to zero for standard input or a keyboard
 * channel tag before arming. Prefer the typed wrappers below.
 * KOS_WAIT_NOTIFY takes a target identity. YIELD accepts null. Wakeups are
 * hints, so recheck the predicate after returning. Return zero or -errno. */
int kos_process_event(uint8_t operation, struct kos_pid *token);
/** Observe before checking the caller's predicate, then arm with that
 * unchanged token if still false. Repeat on every wake. Each token belongs
 * to this process and the matching operation for less than 2^32 changes.
 * All wrappers return zero or negative errno. A stale epoch returns zero
 * immediately. Call from the main flow of any job, outside callbacks. */
struct kos_wait_token { uint32_t epoch; };

/** Capture the notification sequence for SIGNAL or INPUT. */
int kos_observe(struct kos_wait_token *token);

/** Use the kos_observe token to wait for notifications and child
 * completions without polling a device or setting a retry. */
int kos_wait_signal(const struct kos_wait_token *token);

/** As for SIGNAL, also wake on standard input or the KEYS retry. */
int kos_wait_input(const struct kos_wait_token *token);

/** Capture the combined notification and callback epoch for KEYS or
 * POINTER. Both use a caller-supplied keyboard route when arming. */
int kos_observe_keys(struct kos_wait_token *token);

/** Wait on the kos_observe_keys token for keyboard readiness, notification,
 * callback delivery or a retry. Healthy routes retry at 64 ticks. After
 * HID failure, during backoff or without a probe, retry at 16 ticks.
 * Use zero for standard input or a live direct keyboard tag.
 * Requires enabled interrupts and no
 * active callback, else -KOS_EBUSY. */
int kos_wait_keys(const struct kos_wait_token *token, uint8_t keyboard);

/** As for KEYS, also wait for mouse activity. Borrow this process's
 * selected mouse tag or claim its sole ordinary mouse channel. Missing
 * or ambiguous selection gives -EINVAL, a competing claim -EBUSY.
 * Level 77 uses the KEYS recovery intervals and earlier firmware a
 * three-tick poll. An empty healthy retry restores the mask without
 * waking the caller. WAIT never consumes a report. */
int kos_wait_pointer(const struct kos_wait_token *token, uint8_t keyboard);

/** Capture this job's callback delivery epoch for EVENTS. */
int kos_observe_events(struct kos_wait_token *token);

/** Wait solely on subscribed device posts, without channels, notifications
 * or periodic retries. A single completed callback after kos_observe_events
 * refuses sleep. Requires a subscription (-KOS_ENOENT), enabled interrupts
 * and no active callback (-KOS_EBUSY). */
int kos_wait_events(const struct kos_wait_token *token);

/** One-shot KOS_START_EXCLUSIVE option for the next foreground native EXEC.
 * Clear after a failed lookup. No other bits are defined. */
extern uint8_t kos_next_launch;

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

/** Suspend after an empty foreground poll. Pass zero for standard input
 * or a borrowed live keyboard tag. A nonzero pointer flag also waits
 * on the selected mouse as for kos_wait_pointer. Otherwise use KEYS.
 * Readiness, notification or a subscribed device post can wake sooner.
 * A wake consumes nothing. Poll again on return. Requires enabled IRQs,
 * a running tick and no active handler. Returns zero or negative errno.
 * For a separate durable predicate observe before testing it and use
 * kos_observe_keys and kos_wait_keys to retain the observed epoch. */
int kos_input_wait(uint8_t keyboard, uint8_t pointer);

/** Suspend for standard input as in kos_input_wait(0, 0), ignoring errors. */
void idle_input(void);
/** Input readiness is sampled every tick. This advisory call has no effect. */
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
 * unchanged. -KOS_ELOAD means the child failed before program entry.
 * Keep the source unchanged throughout starting. NULL path or output,
 * empty path or bad length give -KOS_EINVAL.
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
