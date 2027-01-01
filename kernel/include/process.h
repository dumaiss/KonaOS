/*
 * KonaOS process lifecycle contract (kernel-private).
 *
 * DATA5 is the system home of the process page. Only use record pointers
 * when all provider and copy scopes have returned. A slot owns a private
 * stack and identity until retirement. A completed child retains only a
 * collectable status until wait or parent loss.
 */

#ifndef KONAOS_PROCESS_H
#define KONAOS_PROCESS_H

#include "kos/types.h"
#include "kos/process.h"
#include "exe.h"

#include "kernel/memory/view_layout.h"

#define PROCESS_TABLE_SIZE SR_PROCESSES
_Static_assert(PROCESS_TABLE_SIZE == KOS_PROCESS_SLOTS, "ABI process slot count");
#define PROCESS_KERNEL_PARENT 0xFFu
#define PROCESS_NO_PROCESS 0xFFu
#define PROCESS_FLAG_KERNEL_PARENT KOS_PROCESS_FLAG_KERNEL_PARENT
/* Private. Every later dispatch enters the return trap. */
#define PROCESS_FLAG_KILLED 0x8000u
#define PROCESS(pid) (((struct process *)0xA000u)[(uint8_t)(pid)])
#define PROCESS_NS(pid) ((char *)(0xC000u + ((uint16_t)(pid) << 8)))

/* Only policy owns queue membership. PREPARED and HELD never run until
 * committed and admitted respectively. A completed row has no live pages. */
enum { PROCESS_FREE, PROCESS_RUNNING, PROCESS_PREPARED, PROCESS_READY,
       PROCESS_WAITING, PROCESS_DONE, PROCESS_HELD };
enum { RESUME_FIRST, RESUME_IRQ, RESUME_MASKED };
extern uint8_t process_namespace_page, process_start_flags;
extern uint8_t process_forced, process_peers, process_input;
extern volatile uint8_t process_due;
extern uint8_t process_home[8];
/* Zero means no ready-check route or deadline. EVENTS has neither. */
#define INPUT_RETRY 1u
#define INPUT_SERIAL 2u
#define INPUT_HID 4u
#define INPUT_CONSOLE 8u /* inherited HID with serial rescue */
#define INPUT_MOUSE 128u
#define INPUT_READY (INPUT_SERIAL | INPUT_HID | INPUT_CONSOLE | INPUT_MOUSE)
/* One generation-bearing channel, whose owner is stored as pid + 1.
 * Work 1 classifies a level. Work 2 reconciles a mask change. */
extern uint8_t input_mouse_tag, input_mouse_owner, input_mouse_parked, input_mouse_endpoint;
extern uint8_t input_work, input_delay, input_legacy, input_visited;
int input_claim(uint8_t tag, uint8_t endpoint);
void input_release(uint8_t pid, uint8_t tag);
/* Sample metadata. A console hint itself denotes a retained owner byte. */
#define INPUT_OWNER 16u
#define INPUT_SHORT 32u
/* Aggregate only. At least one HID-related retry exceeds 16 ticks. */
#define INPUT_LONG 64u
/** Free-running CTC2 count. The interrupt writes both bytes in one store. */
extern volatile uint16_t process_clock;
extern volatile uint8_t process_age;
extern uint8_t process_limit;
/** Return non-consuming hints for the selected route bits. System home,
 * DI, no live provider. Restore DATA5 before reading another record. */
uint8_t input_sample(uint8_t routes);
/** Bind the record and namespace pages before the home mapping is captured. */
int process_init(void);
/** Borrow DATA6 in serialized policy, returning the exact displaced page. */
uint8_t process_namespace_open(void);
/** Restore DATA6 before leaving the scope. */
void kos_map_data6(uint8_t page);

/** Terminal result of the separate boot launch only. */
extern uint16_t process_last_status;
extern uint8_t process_last_load_failed;

/* Private RST 30h selector. Valid only while the running child holds its FILE.
 * The prefix is lent to the kernel until its last step replaces it. */
#define PROCESS_LOAD_STEP 0xF6u
#define PROCESS_LOAD_MAPS 0x0180u
#define PROCESS_LOAD_LOOP 0x01C0u
#define PROCESS_LOAD_TOP  0x0200u
/** Execute one private operation on the common gate stack. Only intermediate
 * steps return. Failure retires the child and success enters its program. */
void process_load(void);
/** VFS CODE selected, current child page zero installed. No borrowed pointers
 * survive return. Negative means failure, zero more work, one final entry. */
int process_load_step(void);
/** Release the executable once under VFS policy, including abandoned loads. */
void process_load_close(uint8_t pid);
/** DI, system bank and no live scopes. Discard the gate frame and enter
 * the common launcher on an empty stack. No return to the bootstrap. */
void kos_process_load_finish(void);

/**
 * Packed six-byte prepared-child value, owned by caller stack from successful
 * prepare through launch. pid identifies a PREPARED slot with reserved pages;
 * entry/stack_top are logical addresses. It owns no independent allocation
 * and is published only on success.
 */
struct process_child {
	uint8_t  pid;   /* slot index 0-31                    */
	uint8_t  page0;  /* page-0 identity                   */
	uint16_t entry; /* child logical entry address        */
	uint16_t stack_top; /* the exclusive top: SP at launch  */
};

/**
 * Kernel-launcher depth-zero composition of process_prepare and
 * process_launch. path is a borrowed NUL-terminated VFS path, absolute or
 * relative to root; path and status must be nonnull, readable/writable in
 * stable system storage. On success write the child exit status after
 * resumption and return EXE_EXEC_OK. Translate prepare errors to
 * EXE_EXEC_ERR_ROMFS/TYPE/NOSPACE/READ, preserving granular validation codes;
 * failed preparation does not write status.
 */
int process_exec(const char *path, uint16_t *status);

struct process_extent;

/**
 * Prepare a suspended child from a borrowed canonical path. Hold the PATH
 * workspace through return when the path lives there. NULL extent selects
 * the whole file; a nonnull request carries explicit byte coordinates.
 * The tail must already be validated in the caller's working mapping.
 * Publish child only on success. The prepared child owns the source until entry or retirement,
 * and failure unwinds any partial child before returning the refusal.
 */
int process_prepare(const char *path, uint8_t parent_pid, uint16_t args,
		    uint16_t args_length, struct process_child *child,
		    const struct process_extent *extent);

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

/* process_prepare: the slot, the child's pages (logical pages 0-6;
 * entry 7 the common page), its DAT image, page zero (the entry stubs
 * and the startup block with the caller's tail, read through the
 * caller's current mapping), the image and its BSS.  0 and `child`
 * filled, or -KOS_ENOSPC with nothing allocated. */
int process_prepare_program(const struct process_program *program,
			    uint8_t parent_pid, uint16_t args,
			    uint16_t args_length, struct process_child *child);

#endif /* KOS_TARGET_TEST_BUILD */

/**
 * Start a root using the boot stack or stage a child for dispatch after
 * the syscall body unwinds. A refused service visit releases the prepared
 * child and returns its negative error. Root success returns zero after
 * exit. User success returns zero to dispatch only. The application
 * receives its result from the waiting parent row.
 */
int process_launch(const struct process_child *child);

/**
 * Return the lifecycle-owned RUNNING identity or PROCESS_NO_PROCESS; no table
 * scan or validity check is performed.
 */
uint8_t process_current_pid(void);
/**
 * Return the current slot page-zero identity, or FFh when there is no valid
 * current pid. This is a physical page identity, not an aperture or complete
 * mapping.
 */
uint8_t process_current_page0(void);

/**
 * Pop a FREE slot, including pid 0, and clear it to PREPARED with a new
 * generation and no parent or leader. Pages and CWD are not allocated
 * here. Return pid 0..31 or -KOS_ENOSPC. Caller serializes process lifecycle
 * and completes loading or releases the slot.
 */
int process_slot_alloc(void);
/** Return an already retired slot to the free list. */
void process_recycle(uint8_t pid);
/**
 * Roll back a valid prepared slot; out-of-range pid is ignored. Close VFS
 * state, invalidate activations/views before object pages, release RT
 * ownership and remaining pages, then recycle the slot. No parent
 * continuation is resumed. Caller must not release the executing process
 * through this helper.
 */
void process_slot_release(uint8_t pid);

/** Save the boot launcher and enter the staged root. Returns on root exit. */
void kos_process_boot(void);

/** Under DI consume the staged parent return, or FFh for the boot launcher. */
void kos_process_resume(uint8_t parent);

#if defined(__SDCC)
_Static_assert(sizeof(struct process) == 256, "one process per high byte");
_Static_assert(sizeof(struct process_child) == 6, "prepared child must be 6 bytes");
#endif

/**
 * Current RUNNING pid or PROCESS_NO_PROCESS, owned by process lifecycle;
 * transiently no current pid during exit cleanup.
 */
extern uint8_t process_running_pid;

/**
 * Shared 64-byte nucleus-owned staging for serialized syscall copy helpers.
 * Consumers bound chunks, supply validated caller ranges and do not retain
 * bytes across calls. Storage survives caller mapping changes; no
 * reentrant/IRQ use.
 */
extern uint8_t kos_user_copy_staging[];

/**
 * Retire the running process and dispatch eligible work. Never return to
 * the child caller. Detach the running slot before closing
 * VFS, views/activations, objects, RT and pages. Drop cached image identity
 * before selecting the next home state. Panic if no current pid. Teardown
 * helper return statuses are not propagated. Caller execution stack is
 * abandoned by the resume gate.
 */
void process_exit(uint16_t status);
/**
 * Raw entry-return trap target: delegate to process_exit with KOS_EFAULT,
 * or KOS_STATUS_KILLED for a process ended by KILL.
 * This path never returns and owns no independent cleanup algorithm.
 */
void process_abort(void); /* exit with KOS_EFAULT (raw entry return) */

#endif /* KONAOS_PROCESS_H */
