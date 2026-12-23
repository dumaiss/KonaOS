/**
 * process/startup ABI. Loader writes version1 raw tail
 * block0080h..00FFh in process page zero and launches with HL=0080h on
 * permanent stack. Raw bytes are transported verbatim; SDK copies tail before
 * crossings can reuse page zero, then parses it. The block's last two bytes
 * carry the process's standard output and input channel handles (0 when the
 * launch bound none). GETINFO six-byte record uses
 * process slot pid and physical page-zero identity. Synchronous exec nesting and
 * record layouts below are stable ABI values.
 */

#ifndef KOS_PROCESS_H
#define KOS_PROCESS_H

#include "kos/types.h"

/* Opaque EXEC data in process page zero. Startup initializes both spans
 * to zero, then copies a non-kernel parent's OUT into the child's IN.
 * The kernel never interprets or forwards IN. Each process owns its bytes.
 * Callers must retire OUT on every launch result, including refusal. */
#define KOS_EXEC_IN       0x0040u
#define KOS_EXEC_OUT      0x0050u
#define KOS_EXEC_BYTES    12u

#define KOS_STARTUP_BASE     0x0080u /* startup block address            */
#define KOS_STARTUP_VERSION  1u      /* block version byte               */
#define KOS_STARTUP_TAIL_MAX 123u    /* largest accepted args_length     */

/**
 * 128-byte startup view at0080h: version1,length<=123,raw tail plus NUL,
 * then the standard output and input channel handles at 00FEh and 00FFh.
 * Loader owns page-zero construction; program borrows until crossing can reuse
 * page zero. crt0 copies tail into permanent data before parsing. SDCC
 * layout is packed without inserted field padding; multibyte fields are
 * little-endian. Size/offset assertions pin the layout where present. This
 * record owns no allocation.
 */
struct kos_startup {
	uint8_t version;                              /* = 1            */
	uint8_t length;                               /* 0..TAIL_MAX    */
	char    tail[KOS_STARTUP_TAIL_MAX + 1u];      /* NUL-terminated */
	uint8_t stdout_handle;                        /* channel, or 0  */
	uint8_t stdin_handle;                         /* channel, or 0  */
};

/* Page-zero addresses of the two standard channel handles. */
#define KOS_STARTUP_STDOUT 0x00FEu
#define KOS_STARTUP_STDIN  0x00FFu

/* SYS_GETINFO writes a six-byte v1 record at the argument block and
 * returns 6 in HL.  Record flag bit 0 is set when the parent is the
 * kernel launcher (no user parent process). */
#define KOS_GETINFO_SIZE 6u
#define KOS_GETINFO_ABI  1u
#define KOS_PROCESS_FLAG_KERNEL_PARENT 0x0001u

/**
 * Six-byte GETINFO v1 snapshot: size/ABI/pid, physical page-zero identity, and parent flag bits. Caller owns
 * writable copy; pid is slot0..6, page0 is not a free-page allocator result.
 * SDCC layout is packed without inserted field padding; multibyte
 * fields are little-endian. Size/offset assertions pin the layout where
 * present. This record owns no allocation.
 */
struct kos_info_record {
	uint8_t  size;  /* = KOS_GETINFO_SIZE  */
	uint8_t  abi;   /* = KOS_GETINFO_ABI   */
	uint8_t  pid;   /* process slot 0-6    */
	uint8_t  page0;  /* process page-zero identity */
	uint16_t flags; /* KOS_PROCESS_FLAG_*  */
};

/** A kernel-parent shell requests a fresh desktop with this exit status.
 * Only the desktop launcher acts on it, after shell and terminal teardown.
 * Ordinary root shell exits remap both control values to KOS_EIO. No value
 * is reserved for a nested process or another application. */
#define KOS_ROOT_DESKTOP 0x4B56u

/** A kernel-parent shell could not establish its identity or console.
 * A shell launcher attempts the recovery monitor instead of retrying. */
#define KOS_ROOT_SHELL_FAILED 0x4B45u

/* Nesting geometry.  KOS_EXEC_MAX_DEPTH user processes may
 * form one synchronous exec chain; the kernel launcher sits at depth 0.
 * The private frame-save geometry derived from this value lives in
 * kernel/include/process.h. */
#define KOS_EXEC_MAX_DEPTH 4u

#if defined(__SDCC)
_Static_assert(KOS_STARTUP_BASE + 2u + KOS_STARTUP_TAIL_MAX + 1u + 2u == 0x0100u,
	       "the startup block must exactly fill 0080h-00FFh");
_Static_assert(sizeof(struct kos_startup) == 2u + KOS_STARTUP_TAIL_MAX + 1u + 2u,
	       "the startup block view must match the page-zero layout");
_Static_assert(KOS_STARTUP_BASE + __builtin_offsetof(struct kos_startup, stdout_handle) ==
	       KOS_STARTUP_STDOUT, "the standard output handle address");
_Static_assert(sizeof(struct kos_info_record) == KOS_GETINFO_SIZE,
	       "getinfo record must be 6 packed bytes");
_Static_assert(__builtin_offsetof(struct kos_info_record, page0) == 3,
               "getinfo page0 offset");
_Static_assert(__builtin_offsetof(struct kos_info_record, flags) == 4,
	       "getinfo flags offset");
#endif

#endif /* KOS_PROCESS_H */
