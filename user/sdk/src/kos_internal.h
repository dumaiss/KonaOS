/**
 * kos_internal.h: SDK implementation/contracts. Public declarations own
 * caller-facing behavior; definitions document local state and ordering.
 */

#ifndef KOS_SRC_INTERNAL_H
#define KOS_SRC_INTERNAL_H

#include "kos/event.h"
#include "kos/fs.h"
#include "kos/ipc.h"
#include "kos/syscall.h"
#include "kos/seg.h"
#include "kos/xmem.h"
#include "kos/rt.h"
#include "kos/setting.h"

/**
 * SDK-private typed overlay over runtime.asm16-byte low-data scratch. Every
 * union alternative borrows input/output buffers only during synchronous
 * crossing; wrappers overwrite one another. Event trampoline saves the
 * low-data section only, not arbitrary SDK globals; serialize ordinary use.
 */
union kos_syscall_block {
	uint8_t storage[16];
	struct kfs_path_args    path;
	struct kfs_open_args    open;
	struct kfs_io_args      io;
	struct kfs_seek_args    seek;
	struct kfs_stat_args    stat;
	struct kfs_readdir_args readdir;
	struct kfs_getcwd_args  getcwd;
	struct kfs_rename_args  rename;
	struct kos_ns_op_args   ns_op;
	struct kfs_fd_args      fd;
	struct kos_exec_args    exec;
	struct kos_start_args start;
	struct kos_wait_args wait;
	struct kos_notify_mask_args notify_mask;
	struct kos_wait_mask_args wait_mask;
	struct kos_exec_origin_args exec_origin;
	struct kos_notify_args  notify;
	struct kos_xmem_alloc_args xmem_alloc;
	struct kos_xmem_free_args  xmem_free;
	struct kos_xmem_io_args    xmem_io;
	struct kos_xmem_info_args  xmem_info;
	struct kos_xmem_name_args  xmem_name;
	struct kos_view_prepare_args view_prepare;
	struct kos_view_release_args view_release;
	struct kos_personality_args personality;
	struct kos_setting_args    setting;
	struct kos_seg_info_args   seg_info;
	struct kos_rt_register_args rt_register;
	struct kos_rt_info_args     rt_info;
};

/**
 * runtime.asm-owned16-byte low-window union scratch overwritten by syscall
 * wrappers; arguments/replies live only through serialized call. Event
 * trampoline backs up marshaling section, not all SDK state.
 */
extern union kos_syscall_block kos_scratch;
#if defined(__SDCC)
_Static_assert(sizeof(union kos_syscall_block) == 16, "low syscall scratch size");
#endif

/**
 * One RST 30h system call (gate.asm): A = number, HL = block, which must lie
 * wholly in 0100h..1FFFh (kos_scratch or the namespace blocks).  Returns the
 * primary result, or -errno when the gate refused with carry; EXEC uses its own gate because its status may have bit 15 set.  Serialized: the blocks are shared.
 */
int kos_syscall(unsigned char number, void *block);

/**
 * The process's standard output and input channels: the handles the
 * launcher wrote into the startup block (0 when absent, which every call
 * refuses with -KOS_EINVAL).  Unbind clears the matching slot.
 */
#define kos_stdout_channel() (*(const unsigned char *)KOS_STARTUP_STDOUT)
#define kos_stdin_channel()  (*(const unsigned char *)KOS_STARTUP_STDIN)

/** Optional permanent console callback installed when a batch starts. */
extern int (*kos_output_flush)(void);

/**
 * Optional process-lifetime stream-exit hook kos_stream_flush:NULL until
 * fopen, then kos_stdio_flush_all. Called after console flush; failures
 * ignored. This row is a function-pointer variable declaration, not a callable
 * void routine.
 */
extern void (*kos_stream_flush)(void);

/** Permanent exit hook for a participating foreground terminal. */
extern int (*kos_session_finish)(void);
/** Set by the EXEC-specific gate only on carry-clear completion. */
extern uint8_t kos_exec_ran;
int kos_exec_gate(void);
extern uint8_t kos_next_launch;
/** Bounded length for any START path or tail. Null is empty, FFFFh is overlong. */
uint16_t kos_launch_length(const char *text, uint8_t limit);

#endif /* KOS_SRC_INTERNAL_H */
