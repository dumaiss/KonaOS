/* KonaOS Mk2 process lifecycle contract (kernel-private).
 *
 * A fixed seven-entry table describes process-owned pages and synchronous
 * parent/child execution. One process runs at a time, with a bounded exec
 * chain. The loader prepares pages, segment objects and views; the common
 * launch/resume gate preserves the exact parent mapping, SP and IFF.
 * Call process_prepare/process_launch with the system DAT selected and a
 * common stack. Kernel continuations use the boot stack; user continuations
 * use the syscall gate stack. This interface is not the public syscall ABI. */

#ifndef KONAOS_PROCESS_H
#define KONAOS_PROCESS_H

#include "kos/types.h"
#include "kos/process.h"
#include "exe.h"

/* Fixed process-table capacity, independent of physical page allocation. */
#define PROCESS_TABLE_SIZE 7u

/* Nesting geometry.  KOS_EXEC_MAX_DEPTH user processes may
 * form one synchronous exec chain; the kernel launcher sits at depth 0:
 *
 *   kernel launcher (boot stack)
 *     +- shell       depth 1: kernel continuation, no saved gate frame
 *        +- IDE      depth 2: frame save #0 holds the shell's SYS_EXEC
 *           +- compiler  depth 3: frame save #1 holds the IDE's
 *              +- linker  depth 4: frame save #2 holds the compiler's
 *                 linker calls SYS_EXEC -> KOS_EBUSY (before allocation)
 *
 * So there are exactly KOS_EXEC_MAX_DEPTH - 1 frame-save areas: the
 * outermost process is launched by the kernel from the boot stack and
 * needs no copy.  The continuation arrays carry one saved launcher
 * context (SP, latch, IFF) per depth.  The value itself is owned by the
 * public ABI header abi/kos/process.h. */

/* Gate-frame save size.  Measured in the simulator from the acceptance
 * image: the launch gate's captured continuation SP is exactly
 * kos_gate_stack_top - 32 at every depth in the chain (the gate's saved
 * registers, the SYS_EXEC frame and the process_launch() frame), so
 * 32 + 25% = 40 rounds up to 16-byte units as KOS_EXEC_FRAME_SAVE = 48.
 * The save areas live in permanent common memory beside the gate stack
 * they copy, so their size is not part of the nucleus arena budget. */
#define KOS_EXEC_FRAME_SAVE 48u

/* Headroom between the frame the preflight measures and the frame the
 * launch gate actually copies.  The preflight runs in the SYS_EXEC
 * handler frame (measured 21 bytes); the copy starts in the deeper
 * process_launch() frame (measured 32 bytes), because the compiler keeps
 * live values in registers across the launch call.  A conservative bound
 * keeps an oversize frame from reaching the copy: the preflight rejects
 * the handler frame above KOS_EXEC_FRAME_SAVE - KOS_EXEC_FRAME_SLACK.
 * The simulator test asserts the copied length itself stays inside
 * KOS_EXEC_FRAME_SAVE at every depth. */
#define KOS_EXEC_FRAME_SLACK 16u

#if defined(__SDCC)
_Static_assert(KOS_EXEC_FRAME_SAVE % 16u == 0u,
	       "the exec frame save must be a 16-byte multiple");
_Static_assert(KOS_EXEC_FRAME_SAVE > KOS_EXEC_FRAME_SLACK,
	       "the exec frame preflight limit must stay positive");
#endif

/* Parent identity markers. */
#define PROCESS_KERNEL_PARENT 0xFFu /* no user parent descriptor     */
#define PROCESS_NO_PROCESS    0xFFu /* no RUNNING process            */

/* Descriptor / getinfo flags.  The kernel-parent bit is shared by the
 * descriptor and the native getinfo record (see kos/process.h), so the
 * two must stay value-identical; kernel/syscall.c asserts the pairing. */
#define PROCESS_FLAG_KERNEL_PARENT KOS_PROCESS_FLAG_KERNEL_PARENT

/* Slot states.  A slot is SUSPENDED while a load is being built and
 * RUNNING while its child executes; exit returns it to FREE. */
enum {
	PROCESS_FREE = 0,
	PROCESS_RUNNING,
	PROCESS_SUSPENDED
};

/* `bank` is the process's page-0 identity. Its memory is described by
 * kos_dat_images[pid]; views and activations are owner-indexed records. */
struct process {
	uint8_t  state;       /* PROCESS_*                          */
	uint8_t  bank;        /* page-0 identity                   */
	uint8_t  parent;      /* pid or PROCESS_KERNEL_PARENT       */
	uint16_t flags;       /* PROCESS_FLAG_*                     */
};

/* Fixed table (nucleus data), exported for acceptance inspection. */
extern struct process process_table[PROCESS_TABLE_SIZE];

/* Status of the most recently exited child, handed to the parent after
 * the common resume gate returns control to process_exec(). */
extern uint16_t process_last_status;

/* A prepared (loaded, not yet running) child.  process_prepare() fills
 * it; process_launch() enters it. */
struct process_child {
	uint8_t  pid;   /* slot index 0-6                     */
	uint8_t  bank;  /* page-0 identity                   */
	uint16_t entry; /* child logical entry address        */
	uint16_t stack_top; /* the exclusive top: SP at launch  */
};

/* Execute one child synchronously from a VFS path.
 *
 * This is the kernel launcher's convenience wrapper over
 * process_prepare() + process_launch(); it is the depth-0 caller (the
 * parent is PROCESS_KERNEL_PARENT).  On success the child ran to SYS_EXIT
 * (or returned through the common trap, which synthesizes KOS_EFAULT) and
 * *status receives the u16 exit status; the return value is EXE_EXEC_OK.
 * On failure nothing is executed, process bookkeeping is rolled back
 * exactly, and a negative EXE_EXEC_ERR_* code is returned.
 *
 * `path` is a NUL-terminated VFS path (absolute, or relative to `/`);
 * the EXE image is read through the kernel file API.  `status` must not
 * be null.  SYS_EXEC uses process_prepare()/process_launch() directly so
 * its failures are native KOS_E* codes (docs/abi.md). */
int process_exec(const char *path, uint16_t *status);

/* Prepare a child: every allocating and fallible step (path resolution,
 * slot, pages, the VFS-backed EXE load and validation, page zero, the
 * startup block), with the executable source closed before returning.
 * `parent_pid` is the caller's pid or PROCESS_KERNEL_PARENT.  `args` and
 * `args_length` are the caller's raw command tail in `parent_pid`'s
 * current mapping (`args_length` 0..KOS_STARTUP_TAIL_MAX; `args` is
 * ignored when the length is 0); the kernel copies it verbatim into the
 * child's startup block at 0080h and NUL-terminates it.  The `args`
 * window is validated by the SYS_EXEC preflight, not here.  Returns 0 and
 * fills `child`, or a negative code: a native -KOS_E* value for
 * path/read/allocation failures (KOS_ENOENT, KOS_EISDIR, KOS_ENOSPC, a
 * provider error passed through unchanged), or a EXE_EXEC_ERR_* validation
 * code for a malformed container.  Nothing is published as RUNNING and
 * every failure rolls the slot back to FREE.
 *
 * process_prepare() runs on the caller's stack (the 384-byte gate stack
 * for SYS_EXEC), so it declares no automatic object larger than 32 bytes;
 * it must return completely before process_launch() runs. */
int process_prepare(const char *path, uint8_t parent_pid, uint16_t args,
		    uint16_t args_length, struct process_child *child);

#if KOS_TARGET_TEST_BUILD
/* TEST-ONLY HOOK: a program whose bytes are in ROM, from `offset`
 * in ROM page `page` on. The image loads at EXE_LOAD_BASE; `bss` zeroed
 * bytes follow it, and the stack grows down from KOS_COMMON_BASE. */
struct process_program {
	uint8_t  page;
	uint16_t offset;
	uint16_t size;
	uint16_t bss;
	uint16_t entry;
};

/* Mk2 process_prepare: the slot, the child's pages (logical pages 0-6;
 * entry 7 the common page), its DAT image, page zero (the entry stubs
 * and the startup block with the caller's tail, read through the
 * caller's current mapping), the image and its BSS.  0 and `child`
 * filled, or -KOS_ENOSPC with nothing allocated. */
int process_prepare_program(const struct process_program *program,
			    uint8_t parent_pid, uint16_t args,
			    uint16_t args_length, struct process_child *child);

#endif /* KOS_TARGET_TEST_BUILD */

/* Enter a prepared child through the common launch gate.  Infallible:
 * depth and frame size were preflighted and process_prepare() succeeded.
 * The launching process (when any) is marked SUSPENDED and the current
 * continuation is saved; returns after the child exited and the launcher
 * context was restored.  `child` lives on the caller's stack. */
void process_launch(const struct process_child *child);

/* Diagnostics / acceptance queries. */
uint8_t process_active_count(void);
uint8_t process_current_pid(void);
uint8_t process_current_bank(void);

/* Loader-facing helpers reserve the lowest FREE slot (SUSPENDED) and
 * perform exact failed-load rollback. */
int process_slot_alloc(void);
void process_slot_release(uint8_t pid);

/* --- exec continuation state (kernel/process/launch.asm, common RAM) ---
 *
 * One saved launcher context per nesting depth; index 0 is the kernel
 * launcher on the boot stack (no gate frame).  The common-resident launch
 * gate fills these; the C side only selects the index. */
struct process_continuation {
	uint16_t saved_sp;    /* launcher SP at the launch call site   */
	uint8_t  saved_latch; /* launcher mapping value                 */
	uint8_t  saved_iff;   /* launcher IFF2 (0 = masked)            */
};

extern struct process_continuation
	kos_process_continuations[KOS_EXEC_MAX_DEPTH];
extern uint8_t
	kos_process_frames[KOS_EXEC_MAX_DEPTH - 1][KOS_EXEC_FRAME_SAVE];

/* Gate-stack bytes in use by this call's frame (kos_gate_stack_top - SP
 * as seen by the caller).  Tiny common helper, used by the SYS_EXEC
 * preflight; measures 0 when the caller is not on the gate stack. */
uint16_t kos_process_continuation_size(void);

/* Common-resident launch/resume primitives (kernel/process/launch.asm).
 * The request structs are read before any mapping change and their layout
 * is pinned by _Static_assert. */
struct kos_process_launch_req {
	uint8_t bank;                          /* child page-0 identity       */
	uint16_t entry;                        /* child entry          */
	uint8_t index;                         /* continuation depth   */
	uint16_t stack_top;                    /* SP before the pushes */
};
void kos_process_launch(const struct kos_process_launch_req *req);

struct kos_process_resume_req {
	uint16_t status;                       /* child exit status    */
	uint8_t index;                         /* continuation depth   */
};
void kos_process_resume(const struct kos_process_resume_req *req);

#if defined(__SDCC)
_Static_assert(sizeof(struct process) == 5,
	       "process must be 5 packed bytes");
_Static_assert(sizeof(struct process_child) == 6,
	       "process_child must be 6 packed bytes");
_Static_assert(sizeof(struct kos_process_launch_req) == 6,
	       "launch request must be 6 packed bytes: launch.asm reads "
	       "stack_top at +4");
_Static_assert(sizeof(struct process_continuation) == 4,
	       "process_continuation must be 4 packed bytes");
_Static_assert(sizeof(struct kos_process_resume_req) == 3,
	       "resume request must be 3 packed bytes");
#endif


/* PID of the RUNNING process (PROCESS_NO_PROCESS when none). */
extern uint8_t process_running_pid;

/* Nucleus staging buffer owned by kernel/syscall.c. */
extern uint8_t kos_user_copy_staging[];

/* Process teardown (nucleus, called from the syscall dispatcher /
 * common return trap; never returns - the parent is resumed through
 * kos_process_resume). */
void process_exit(uint16_t status);
void process_abort(void); /* exit with KOS_EFAULT (raw entry return) */

#endif /* KONAOS_PROCESS_H */
