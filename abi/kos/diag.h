/**
 * Recovery diagnostics inspect the caller's current page map. Memory reads
 * accept 0000h-DFFFh and writes accept 0100h-DFFFh. Raw I/O permits 10h-FFh;
 * mapper ports are excluded. SYSTEM_INFO reports common base and an atomic
 * snapshot of IRQ counters. Requests and records are packed little-endian.
 */

#ifndef KOS_DIAG_H
#define KOS_DIAG_H

#include "kos/types.h"

/**
 * RST30 selector for memory-byte read; syscall input/output blocks and
 * carry/primary-result rules are documented in this header. This is the current selector; it allocates no storage.
 */
#define KOS_SYSCALL_DIAG_MEM_READ    0x28u /* 40 */
/**
 * RST30 selector for memory-byte write; syscall input/output blocks and
 * carry/primary-result rules are documented in this header. This is the current selector; it allocates no storage.
 */
#define KOS_SYSCALL_DIAG_MEM_WRITE   0x29u /* 41 */
/**
 * RST30 selector for port input; syscall input/output blocks and
 * carry/primary-result rules are documented in this header. This is the current selector; it allocates no storage.
 */
#define KOS_SYSCALL_DIAG_IO_IN       0x2Au /* 42 */
/**
 * RST30 selector for port output; syscall input/output blocks and
 * carry/primary-result rules are documented in this header. This is the current selector; it allocates no storage.
 */
#define KOS_SYSCALL_DIAG_IO_OUT      0x2Bu /* 43 */
/**
 * RST30 selector for system/IRQ information query; syscall input/output blocks and
 * carry/primary-result rules are documented in this header. This is the current selector; it allocates no storage.
 */
#define KOS_SYSCALL_DIAG_SYSTEM_INFO 0x2Du /* 45 */

#define KOS_DIAG_MEM_READ_MIN   0x0000u /* page zero is readable          */
#define KOS_DIAG_MEM_READ_MAX   0xDFFFu
#define KOS_DIAG_MEM_WRITE_MIN  0x0100u /* page zero is protected  */
#define KOS_DIAG_MEM_WRITE_MAX  0xDFFFu
#define KOS_DIAG_IO_PORT_MIN    0x10u  /* 00h-0Fh are mapper ports        */
#define KOS_DIAG_IO_PORT_MAX    0xFFu


/** Two-byte request: read address in the caller's current map. */
struct kos_diag_mem_read_args {
	uint16_t address; /* 0000h-DFFFh */
};

/** Three-byte request: write value at address in the caller's current map. */
struct kos_diag_mem_write_args {
	uint16_t address; /* 0100h-DFFFh */
	uint8_t value;
};

/**
 * Recovery I/O request with port10h..FFh and optional output byte. Caller owns
 * request; accepted I/O may change peripheral state and is not an ordinary
 * device-hold API. SDCC layout is packed without inserted field
 * padding; multibyte fields are little-endian. Size/offset assertions pin layout where present. This record owns no allocation.
 */
struct kos_diag_io_in_args {
	uint8_t  port;     /* 10h-FFh                              */
};

/**
 * Recovery I/O request with port10h..FFh and optional output byte. Caller owns
 * request; accepted I/O may change peripheral state and is not an ordinary
 * device-hold API. SDCC layout is packed without inserted field
 * padding; multibyte fields are little-endian. Size/offset assertions pin layout where present. This record owns no allocation.
 */
struct kos_diag_io_out_args {
	uint8_t  port;     /* 10h-FFh                              */
	uint8_t  value;    /* byte to write                        */
};

#define KOS_DIAG_SYSTEM_INFO_SIZE 9u
#define KOS_DIAG_SYSTEM_INFO_ABI  2u

/** Caller-owned system snapshot; IRQ fields are sampled atomically. */
struct kos_diag_system_info {
	uint8_t size;              /* = KOS_DIAG_SYSTEM_INFO_SIZE */
	uint8_t abi;               /* = KOS_DIAG_SYSTEM_INFO_ABI */
	uint16_t common_base;
	uint16_t irq_unexpected;   /* dispatches with no source */
	uint16_t irq_unclaimed;    /* dispatches with no handler */
	uint8_t irq_last_source;   /* IRQ_SOURCE_COUNT before any dispatch */
};

#if defined(__SDCC)
_Static_assert(sizeof(struct kos_diag_mem_read_args) == 2,
               "diag mem_read_args packed size");
_Static_assert(__builtin_offsetof(struct kos_diag_mem_read_args, address) == 0,
               "diag mem_read_args address offset");
_Static_assert(sizeof(struct kos_diag_mem_write_args) == 3,
               "diag mem_write_args packed size");
_Static_assert(__builtin_offsetof(struct kos_diag_mem_write_args, address) == 0,
               "diag mem_write_args address offset");
_Static_assert(__builtin_offsetof(struct kos_diag_mem_write_args, value) == 2,
               "diag mem_write_args value offset");
_Static_assert(sizeof(struct kos_diag_io_in_args) == 1,
               "diag io_in_args packed size");
_Static_assert(sizeof(struct kos_diag_io_out_args) == 2,
               "diag io_out_args packed size");
_Static_assert(sizeof(struct kos_diag_system_info) == KOS_DIAG_SYSTEM_INFO_SIZE,
               "diag system_info packed size");
_Static_assert(__builtin_offsetof(struct kos_diag_system_info, size) == 0,
               "diag system_info size offset");
_Static_assert(__builtin_offsetof(struct kos_diag_system_info, abi) == 1,
               "diag system_info abi offset");
_Static_assert(__builtin_offsetof(struct kos_diag_system_info, common_base) == 2,
               "diag system_info common_base offset");
_Static_assert(__builtin_offsetof(struct kos_diag_system_info, irq_unexpected) == 4,
               "diag system_info irq_unexpected offset");
_Static_assert(__builtin_offsetof(struct kos_diag_system_info, irq_unclaimed) == 6,
               "diag system_info irq_unclaimed offset");
_Static_assert(__builtin_offsetof(struct kos_diag_system_info, irq_last_source) == 8,
               "diag system_info irq_last_source offset");
#endif

#endif /* KOS_DIAG_H */
