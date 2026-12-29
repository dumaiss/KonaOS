/**
 * object/namespace ABI. bind resolves borrowed nonempty path1..127bytes
 * to a process-owned channel handle and reports the actual protocol type;
 * the caller then calls the channel with RST 20h (the handle is a channel
 * tag, not an endpoint or table index); unbind releases the channel while
 * provider cleanup errors can be ignored. A process's two standard
 * channels are created at launch and reported in its startup block
 * (process.h); they can be absent and are not inherited instances.
 * Low0100h..1FFFh argument blocks and current caller0100h..DFFFh buffers
 * follow syscall gate validation. Enumeration records and cookie are
 * caller-owned output state; partial output may precede errors. Type
 * numbers, handle constants and packed records below are stable interface
 * values.
 */

#ifndef KOS_OBJECT_H
#define KOS_OBJECT_H

#include "kos/types.h"

/* --- syscall numbers (docs/abi.md section 6) -------------------- */

/**
 * RST30 selector for bind; syscall input/output blocks and
 * carry/primary-result rules are documented in this header. This is the current selector; it allocates no storage.
 */
#define KOS_SYSCALL_BIND    0x06u
/**
 * RST30 selector for unbind; syscall input/output blocks and
 * carry/primary-result rules are documented in this header. This is the current selector; it allocates no storage.
 */
#define KOS_SYSCALL_UNBIND  0x08u
/**
 * RST30 selector for ns enum; syscall input/output blocks and
 * carry/primary-result rules are documented in this header. This is the current selector; it allocates no storage.
 */
#define KOS_SYSCALL_NS_ENUM 0x09u
/**
 * RST30 selector for chdir; syscall input/output blocks and
 * carry/primary-result rules are documented in this header. This is the current selector; it allocates no storage.
 */
#define KOS_SYSCALL_CHDIR   0x0Au
/**
 * RST30 selector for getcwd; syscall input/output blocks and
 * carry/primary-result rules are documented in this header. This is the current selector; it allocates no storage.
 */
#define KOS_SYSCALL_GETCWD  0x0Bu
/**
 * RST30 selector for a namespace operation on a path (struct
 * kos_ns_op_args): KFS_OP_MKDIR, RMDIR, UNLINK, RENAME or STAT
 * (kos/protocol.h).  Carry clear: HL = 0.  Carry set: A = errno.
 */
#define KOS_SYSCALL_NS_OP   0x13u

/* --- 8-bit protocol types ------------------------------------------------ */

/**
 * Bound-object protocol type serial; type identity is distinct from endpoint
 * number/process handle. bind reports actual type and caller checks it.
 */
#define KOS_TYPE_SERIAL  1u
/**
 * Bound-object protocol type video; type identity is distinct from endpoint
 * number/process handle. bind reports actual type and caller checks it.
 */
#define KOS_TYPE_VIDEO   2u
/**
 * Bound-object protocol type block; type identity is distinct from endpoint
 * number/process handle. bind reports actual type and caller checks it.
 */
#define KOS_TYPE_BLOCK   3u
/**
 * Bound-object protocol type input; type identity is distinct from endpoint
 * number/process handle. bind reports actual type and caller checks it.
 */
#define KOS_TYPE_INPUT   4u
/**
 * Bound-object protocol type ioc; type identity is distinct from endpoint
 * number/process handle. bind reports actual type and caller checks it.
 */
#define KOS_TYPE_IOC     5u
/* Type 6 is reserved. */
/**
 * Bound-object protocol type file; type identity is distinct from endpoint
 * number/process handle. bind reports actual type and caller checks it.
 */
#define KOS_TYPE_FILE    7u
/**
 * Bound-object protocol type fs; type identity is distinct from endpoint
 * number/process handle. bind reports actual type and caller checks it.
 */
#define KOS_TYPE_FS      8u
/**
 * Bound-object protocol type sound; type identity is distinct from endpoint
 * number/process handle. bind reports actual type and caller checks it.
 */
#define KOS_TYPE_SOUND   9u
/**
 * Bound-object protocol type timer; type identity is distinct from endpoint
 * number/process handle. bind reports actual type and caller checks it.
 */
#define KOS_TYPE_TIMER   10u
/**
 * Bound-object protocol type mouse; type identity is distinct from endpoint
 * number/process handle. bind reports actual type and caller checks it.
 */
#define KOS_TYPE_MOUSE   11u
/**
 * Bound-object protocol type joy; type identity is distinct from endpoint
 * number/process handle. bind reports actual type and caller checks it.
 */
#define KOS_TYPE_JOY     12u

/* --- standard handle numbers -------------------------------------------- */

/* The SDK stream layer's standard handle numbers.  A process's standard
 * channels are the handles in its startup block (KOS_STARTUP_STDOUT and
 * KOS_STARTUP_STDIN in process.h); no channel handle is below 20h, so these
 * numbers name no channel. */
#define KOS_HANDLE_STDOUT 1u
#define KOS_HANDLE_STDIN  2u
#define KOS_HANDLE_FIRST_BOUND 3u

/* Pathless BIND. Zero path and length, high flags byte = operation,
 * low flags byte = caller's live channel tag. The result is in HL.
 * No name lookup, OPEN or temporary channel. See kos/ipc.h in the SDK. */
#define KOS_CHANNEL_TYPE  0x68u /* actual protocol number */
#define KOS_VIDEO_YIELD   0x69u /* 0 preserved or KOS_YIELD_LOST */
#define KOS_VIDEO_GUARD   0x6au /* ordinary lifetime tag */
#define KOS_MOUSE_NOTIFY_ON  0x6bu /* select this live mouse channel */
#define KOS_MOUSE_NOTIFY_OFF 0x6cu /* drop its readiness claim */
#define KOS_YIELD_LOST    1     /* drawing tag consumed, preservation failed */

/* --- namespace enumeration ---------------------------------------------- */

/* Entry name field: 24 bytes carries any ROMFS name (ROMFS_NAME_SIZE,
 * formats/include/romfs.h) and every `/dev` role name.  `name_length`
 * counts the terminating NUL. */
#define KOS_NS_NAME_MAX   24u
#define KOS_NS_ENTRY_SIZE 28u

#define KOS_NS_ENTRY_CONTAINER 0x01u /* further components may follow */

/* DEVICE bind flag: the caller asks for the object exclusively, so it may
 * reprogram the device beyond its protocol while it holds the handle.  The
 * bind fails with KOS_EBUSY when another handle already holds it that way,
 * and with KOS_ENOTSUP when the endpoint declares no exclusive support. */
#define KOS_BIND_EXCLUSIVE 0x8000u

/**
 * Twenty-eight-byte enumeration output: protocol type (0 for grouping),
 * container flags, name_length including NUL, reserved0 and24-byte zero-padded
 * name. Caller owns snapshot; cookie is separate enumeration state.
 * SDCC layout is packed without inserted field padding; multibyte fields are
 * little-endian. Size/offset assertions pin the layout where present. This
 * record owns no allocation.
 */
struct kos_ns_entry {
	uint8_t type;        /* protocol type, 0 when not bindable    */
	uint8_t flags;       /* KOS_NS_ENTRY_*                        */
	uint8_t name_length; /* bytes incl. the NUL, 1..KOS_NS_NAME_MAX */
	uint8_t reserved;    /* 0                                     */
	char    name[KOS_NS_NAME_MAX]; /* NUL-terminated, zero-padded  */
};

/* --- argument blocks ----------------------------------------------------- */

/**
 * Ten-byte low-window NS_OP block.  `op` is a KFS_OP_* name operation;
 * `path`/`length` name the target (1..127 bytes, resolved against the CWD
 * like bind).  RENAME passes the new name in `path2`/`length2`; STAT passes
 * a 16-byte `struct kfs_stat` destination in `path2` and ignores `length2`;
 * the other operations ignore both.  Partial results are never written.
 * SDCC layout is packed without inserted field padding; multibyte fields
 * are little-endian.  This record owns no allocation.
 */
struct kos_ns_op_args {
	uint8_t  op;       /* KFS_OP_MKDIR..KFS_OP_STAT              */
	uint8_t  reserved; /* 0                                      */
	uint16_t path;
	uint16_t length;
	uint16_t path2;    /* RENAME: new name; STAT: kfs_stat out   */
	uint16_t length2;  /* RENAME: new name length                */
};

/**
 * Eight-byte low-window BIND input path pointer/length/flags and output
 * type/reserved0. Both path fields zero select the channel operations
 * above (output fields zero). Otherwise path borrows 1..127 bytes and returned
 * handle is process-owned and separate from this block. SDCC layout is
 * packed without inserted field padding; multibyte fields are little-endian.
 * Size/offset assertions pin the layout where present. This record owns no
 * allocation.
 */
struct kos_bind_args {
	uint16_t path;
	uint16_t length;
	uint16_t flags;    /* provider-interpreted; KFS_O_* for FILE binds,
			    * KOS_BIND_EXCLUSIVE for DEVICE binds      */
	uint8_t  type;     /* out: the bound object's protocol type       */
	uint8_t  reserved; /* out: 0                                      */
};

/**
 * One-byte low-window UNBIND request naming process-owned8-bit handle.
 * Successful local release does not propagate provider cleanup status; caller
 * owns block only. SDCC layout is packed without inserted field
 * padding; multibyte fields are little-endian. Size/offset assertions pin layout where present. This record owns no allocation.
 */
struct kos_unbind_args {
	uint8_t handle;
};

/**
 * Twelve-byte low-window enumeration block: borrowed path and output array,
 * in/out cookie, byte output capacity and returned count. Partial records can
 * precede errors; SDK max_entries multiplication is caller-bounded.
 * SDCC layout is packed without inserted field padding; multibyte fields are
 * little-endian. Size/offset assertions pin the layout where present. This
 * record owns no allocation.
 */
struct kos_ns_enum_args {
	uint16_t path;
	uint16_t length;
	uint16_t cookie;
	uint16_t out;      /* struct kos_ns_entry destination array */
	uint16_t out_size; /* bytes available at `out`              */
	uint16_t count;    /* out: entries written                  */
};

/**
 * Four-byte low-window borrowed path pointer and1..127byte length, resolved
 * against process CWD. Nucleus validates/normalizes before publishing
 * canonical CWD; record owns no string. SDCC layout is packed without
 * inserted field padding; multibyte fields are little-endian. Size/offset assertions pin layout where present. This record owns no allocation.
 */
struct kos_chdir_args {
	uint16_t path;
	uint16_t length;
};

/**
 * Four-byte low-window writable output pointer/capacity including NUL. Success
 * copies canonical CWD and primary result excludes NUL. Caller owns
 * destination. SDCC layout is packed without inserted field padding;
 * multibyte fields are little-endian. Existing size/offset assertions remain
 * unchanged. This record owns no allocation.
 */
struct kos_getcwd_args {
	uint16_t buffer;
	uint16_t length;
};

#if defined(__SDCC)
_Static_assert(sizeof(struct kos_ns_entry) == KOS_NS_ENTRY_SIZE,
	       "namespace entry must be 28 packed bytes");
_Static_assert(__builtin_offsetof(struct kos_ns_entry, name) == 4,
	       "namespace entry name offset");
_Static_assert(sizeof(struct kos_bind_args) == 8,
	       "bind argument block must be 8 packed bytes");
_Static_assert(__builtin_offsetof(struct kos_bind_args, type) == 6,
	       "bind type offset");
_Static_assert(sizeof(struct kos_unbind_args) == 1,
	       "unbind argument block must be 1 packed byte");
_Static_assert(sizeof(struct kos_ns_enum_args) == 12,
	       "ns_enum argument block must be 12 packed bytes");
_Static_assert(__builtin_offsetof(struct kos_ns_enum_args, cookie) == 4,
	       "ns_enum cookie offset");
_Static_assert(__builtin_offsetof(struct kos_ns_enum_args, count) == 10,
	       "ns_enum count offset");
_Static_assert(sizeof(struct kos_ns_op_args) == 10,
	       "ns_op argument block must be 10 packed bytes");
_Static_assert(__builtin_offsetof(struct kos_ns_op_args, path2) == 6,
	       "ns_op second path offset");
_Static_assert(sizeof(struct kos_chdir_args) == 4,
	       "chdir argument block must be 4 packed bytes");
_Static_assert(__builtin_offsetof(struct kos_chdir_args, path) == 0,
	       "chdir path offset");
_Static_assert(sizeof(struct kos_getcwd_args) == 4,
	       "getcwd argument block must be 4 packed bytes");
_Static_assert(__builtin_offsetof(struct kos_getcwd_args, buffer) == 0,
	       "getcwd buffer offset");
#endif

#endif /* KOS_OBJECT_H */
