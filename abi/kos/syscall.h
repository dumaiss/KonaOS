/**
 * syscall register ABI. RST30 entry A=selector,HL=low argument pointer;
 * carry-set A=errno,carry-clear HL=primary result (CALL may return signed
 * negative provider status with carry clear). Gate restores BC,DE,IX,IY,caller
 * SP,map and saved interrupt state; AF/HL are results, other flags/alternate
 * registers are unspecified. uses system/working DAT contexts with process
 * page-zero identity, not latch modes. Argument blocks wholly0100h..1FFFh;
 * ordinary buffers0100h..DFFFh under specific syscall rules. The SDK owns
 * private SDCC calling conventions and shared low-data staging. Packed process
 * blocks and selector values below are authority; unknown selectors return
 * ENOSYS.
 */

#ifndef KOS_SYSCALL_H
#define KOS_SYSCALL_H

#include "kos/types.h"
#include "kos/errno.h"
#include "kos/process.h"

/**
 * RST30 selector for exit; syscall input/output blocks and
 * carry/primary-result rules are documented in this header. This is the current selector; it allocates no storage.
 */
#define KOS_SYSCALL_EXIT          0x00u
/**
 * RST30 selector for getinfo; syscall input/output blocks and
 * carry/primary-result rules are documented in this header. This is the current selector; it allocates no storage.
 */
#define KOS_SYSCALL_GETINFO       0x04u
/**
 * RST30 selector for exec; syscall input/output blocks and
 * carry/primary-result rules are documented in this header. This is the current selector; it allocates no storage.
 */
#define KOS_SYSCALL_EXEC          0x05u
/** Execute the native image inside a checked byte extent of one source file. */
#define KOS_SYSCALL_EXEC_EXTENT   0x14u
/** Copy the running process’s canonical executable source path. */
#define KOS_SYSCALL_EXEC_ORIGIN   0x15u
/**
 * RST30 selector for reboot; syscall input/output blocks and
 * carry/primary-result rules are documented in this header. This is the current selector; it allocates no storage.
 */
#define KOS_SYSCALL_REBOOT        0x0Cu
/**
 * RST30 selector for notify; syscall input/output blocks and
 * carry/primary-result rules are documented in this header. This is the current selector; it allocates no storage.
 */
#define KOS_SYSCALL_NOTIFY        0x0Du
/**
 * RST30 selector for event return; syscall input/output blocks and
 * carry/primary-result rules are documented in this header. This is the current selector; it allocates no storage.
 */
#define KOS_SYSCALL_EVENT_RETURN  0x0Eu

/**
 * Inclusive low-window start0100h for argument blocks; syscall input/output
 * blocks and carry/primary-result rules are documented in this header. Current selector; no storage or ownership.
 */
#define KOS_SYSCALL_WINDOW_BASE 0x0100u /* argument blocks begin here */
/**
 * Exclusive low argument-window end2000h; complete blocks must fit.
 * syscall input/output blocks and carry/primary-result rules are documented in
 * this header. This is the current selector; it allocates no storage.
 */
#define KOS_SYSCALL_WINDOW_END  0x2000u /* exclusive low argument-window end */
#define KOS_USER_BUFFER_BASE    0x0100u /* read/write buffer window   */
#define KOS_USER_BUFFER_END     0xE000u /* exclusive; common begins   */

/**
 * Two-byte low-window exit status. Termination releases child resources and
 * resumes parent; malformed exit block synthesizes EFAULT. Block does not
 * survive process lifetime. SDCC layout is packed without inserted
 * field padding; multibyte fields are little-endian. Size/offset assertions pin layout where present. This record owns no allocation.
 */
struct kos_exit_args {
	uint16_t status;
};

/**
 * Eight-byte low-window borrowed path/length and raw tail/length. Tail0
 * ignores pointer, otherwise at most 123 bytes; path is 1..127 bytes. Kernel validates
 * geometry, prepares child and resumes parent synchronously after exit; no
 * child handle ownership in this record. SDCC layout is packed without
 * inserted field padding; multibyte fields are little-endian. Size/offset assertions pin layout where present. This record owns no allocation.
 */
struct kos_exec_args {
	uint16_t path;
	uint16_t length;
	uint16_t args;        /* raw tail bytes, or 0 when args_length is 0 */
	uint16_t args_length; /* 0..KOS_STARTUP_TAIL_MAX                     */
};

/**
 * Sixteen-byte EXEC_EXTENT request. The first eight bytes use the EXEC path
 * and tail layout. Base and length select a positive byte range in the open
 * source with exclusive end <= 7FFFFFFFh. All words are little-endian.
 * Carry and the complete child status follow EXEC.
 */
struct kos_exec_extent_args {
	struct kos_exec_args exec;
	uint32_t base;
	uint32_t length;
};

/**
 * Four-byte EXEC_ORIGIN request. Borrow the writable buffer in the current
 * working mapping. Capacity includes the terminating NUL. With carry clear,
 * HL is the path byte count excluding NUL. EINVAL covers an invalid logical
 * buffer or insufficient capacity, EFAULT invalid backing, and ENOENT absent
 * origin. Refusal leaves the buffer unchanged.
 */
struct kos_exec_origin_args {
	uint16_t buffer;
	uint16_t capacity;
};

/** SYS_REBOOT attempts IOC controller reset. Missing IOC is ENODEV,
 * RT ownership EBUSY, a returning reset attempt EIO regardless of provider
 * status. Successful external reset does not return. No argument block and
 * no local ROM jump or universal peripheral quiesce. */

/**
 * Six-byte low-window subscription request: narrowed
 * handle,reserved0,handler,trampoline addresses. Handler0 removes
 * subscription. Permanent callable code and program stack must obey
 * nonnested-event restrictions; block is borrowed only during syscall.
 * SDCC layout is packed without inserted field padding; multibyte fields are
 * little-endian. Size/offset assertions pin the layout where present. This
 * record owns no allocation.
 */
struct kos_notify_args {
	uint8_t handle;
	uint8_t reserved; /* 0 */
	uint16_t handler; /* void (*)(unsigned count, unsigned missed) */
	uint16_t trampoline; /* the libkos entry the nucleus returns to */
};

/* SYS_EVENT_RETURN 0Eh - return from an event handler; takes no argument
 * block and does not return.  The libkos trampoline issues it after the
 * handler returned: the nucleus clears the "handler running" flag, hands
 * the next pending event to the same frame when there is one, and
 * otherwise unwinds the frame to the interrupted code.  Calling it without
 * a handler running is KOS_EINVAL. */

#if defined(__SDCC)
_Static_assert(sizeof(struct kos_exit_args) == 2,
	       "exit argument block must be 2 packed bytes");
_Static_assert(sizeof(struct kos_exec_args) == 8,
	       "exec argument block must be 8 packed bytes");
_Static_assert(sizeof(struct kos_exec_extent_args) == 16 &&
	       __builtin_offsetof(struct kos_exec_extent_args, base) == 8 &&
	       __builtin_offsetof(struct kos_exec_extent_args, length) == 12,
	       "extent follows the unmodified eight-byte EXEC prefix");
_Static_assert(sizeof(struct kos_exec_origin_args) == 4,
	       "origin argument block must be four packed bytes");
_Static_assert(sizeof(struct kos_notify_args) == 6,
	       "notify argument block must be 6 packed bytes");
_Static_assert(__builtin_offsetof(struct kos_notify_args, handler) == 2,
	       "notify handler must follow the two byte header");
_Static_assert(__builtin_offsetof(struct kos_notify_args, trampoline) == 4,
	       "notify trampoline must be the last word");
_Static_assert(__builtin_offsetof(struct kos_exec_args, path) == 0,
	       "exec path must be the first argument-block word");
_Static_assert(__builtin_offsetof(struct kos_exec_args, length) == 2,
	       "exec length must follow the path word");
_Static_assert(__builtin_offsetof(struct kos_exec_args, args) == 4,
	       "exec args pointer must follow the path length");
_Static_assert(__builtin_offsetof(struct kos_exec_args, args_length) == 6,
	       "exec args length must be the last argument-block word");
#endif

/* The target self-test runner is declared by the test-owned seam
 * header tests/target/include/selftest.h, not by this ABI header. */

#endif /* KOS_SYSCALL_H */
