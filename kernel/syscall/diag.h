/* Diagnostic syscalls validate complete argument blocks before touching
 * state. Memory transfers use kernel/memory/mk2/page_copy.asm and the
 * caller page list; port helpers leave mapping unchanged. */

#ifndef KONAOS_KERNEL_SYSCALL_DIAG_H
#define KONAOS_KERNEL_SYSCALL_DIAG_H

#include "kos/diag.h"

/* Dispatcher helpers shared with kernel/syscall.c: the argument-window
 * rule and the result publication state (written by the asm gate). */
uint8_t kos_syscall_block_ok(uint16_t addr, uint16_t len);
void kos_syscall_success(uint16_t result);
void kos_syscall_error(uint8_t err);

/* Bounded transfer helpers between caller pages and nucleus staging.
 * kos_syscall_buffer_ok checks 0100h-DFFFh and arithmetic bounds. The
 * caller page list preserves buffer identity across DATA/CODE zones. */
#define KOS_SYSCALL_STAGE_SIZE 64u
uint8_t kos_syscall_bank_read(uint16_t user_src, uint16_t length);
uint8_t kos_syscall_bank_write(uint16_t user_dst, uint16_t length);
uint8_t kos_syscall_buffer_ok(uint16_t addr, uint16_t len);
uint8_t kos_syscall_buffer_bank(uint16_t addr);

/* Driver bodies; each takes the raw argument-block pointer from the
 * register ABI (already range-checked only by the window rule inside). */
void kos_diag_mem_read(uint16_t block);
void kos_diag_mem_write(uint16_t block);
void kos_diag_io_in(uint16_t block);
void kos_diag_io_out(uint16_t block);
void kos_diag_bank_info(void);
void kos_diag_system_info(uint16_t block);

/* Bank-7 port helpers (kernel/syscall/diag_io.asm).  The caller has
 * already rejected the ladder-aliased ports 00h-0Fh. */
struct kos_diag_hw_port {
	uint8_t port;
	uint8_t value;
};

uint8_t kos_diag_hw_in(const struct kos_diag_hw_port *port);
void kos_diag_hw_out(const struct kos_diag_hw_port *port);

#endif /* KONAOS_KERNEL_SYSCALL_DIAG_H */
