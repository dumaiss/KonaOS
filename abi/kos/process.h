/**
 * process/startup ABI. Loader writes version1 raw tail
 * block0080h..00FFh in process page zero and launches with HL=0080h on
 * permanent stack. Raw bytes are transported verbatim; SDK copies tail before
 * crossings can reuse page zero, then parses it. The block's last two bytes
 * carry the process's standard output and input channel handles (0 when the
 * launch bound none). GETINFO six-byte record uses
 * process slot and physical page-zero identity. START returns an identity
 * for WAIT. Application nesting consumes the ordinary process resources.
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
#define KOS_PROCESS_SLOTS 32u
#define KOS_PROCESS_FLAG_KERNEL_PARENT 0x0001u

/**
 * Six-byte GETINFO v1 snapshot: size/ABI/pid, physical page-zero identity, and parent flag bits. Caller owns
 * writable copy; pid is slot0..31, page0 is not a free-page allocator result.
 * SDCC layout is packed without inserted field padding; multibyte
 * fields are little-endian. Size/offset assertions pin the layout where
 * present. This record owns no allocation.
 */
struct kos_info_record {
	uint8_t  size;  /* = KOS_GETINFO_SIZE  */
	uint8_t  abi;   /* = KOS_GETINFO_ABI   */
	uint8_t  pid;   /* process slot 0-31    */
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

/** A slot plus nonzero incarnation. Invalid after collection. */
struct kos_pid {
	uint8_t slot;
	uint32_t generation;
};

/* Default level is inherited. No route bits means no standard channels.
 * Independent handles must name compatible, non-exclusive objects. */
#define KOS_START_INTERACTIVE 1u
#define KOS_START_BACKGROUND 2u
#define KOS_START_EXCLUSIVE 4u
#define KOS_START_FOREGROUND 8u
#define KOS_START_HANDLES 16u
#define KOS_START_EXTENT 32u
#define KOS_WAIT_CHILD 0u
#define KOS_WAIT_POLL 1u
#define KOS_WAIT_SIGNAL 2u
#define KOS_WAIT_INPUT 3u
#define KOS_WAIT_OBSERVE 4u
#define KOS_WAIT_NOTIFY 5u
#define KOS_WAIT_YIELD 6u
#define KOS_WAIT_KEYS 7u
#define KOS_WAIT_POINTER 8u
#define KOS_WAIT_EVENTS 9u
#define KOS_WAIT_WATCH_KEYS 10u
#define KOS_WAIT_WATCH_EVENTS 11u
#define KOS_WAIT_KILL 12u
#define KOS_WAIT_SELF 13u
#define KOS_WAIT_ALIVE 14u
#define KOS_WAIT_NOTIFY_MASK 15u
#define KOS_WAIT_MASK 16u

/** Reasons returned by WAIT_MASK. The low four belong to the system. The
 * receiving program defines the high four, which NOTIFY_MASK can set. */
#define KOS_EV_INPUT 0x01u
#define KOS_EV_CHILD 0x02u
#define KOS_EV_DEATH 0x04u
#define KOS_EV_TIMEOUT 0x08u
#define KOS_EV_USER 0xF0u
/** WAIT_MASK ticks: look once, sleep for 1 to KOS_TICKS_MAX ticks of 6.4 ms,
 * or sleep without a limit. Other values are refused. */
#define KOS_POLL 0u
#define KOS_TICKS_MAX 0x7FFFu
#define KOS_FOREVER 0xFFFFu
/** WAIT_MASK flag, valid only with INPUT: the mouse beside the keyboard. */
#define KOS_WAIT_WITH_POINTER 1u

/** Exit status of a program ended by KILL, 128 + 9. */
#define KOS_STATUS_KILLED 137u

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
