/* KonaOS Mk2 diagnostic syscall bodies.
 *
 * Diagnostics validate the complete request before any state change.
 * Bank 0 denotes the caller's current page list; other bank values are
 * rejected. I/O refuses mapper ports. Packed diagnostic records and the
 * public errors are shared with abi/kos/diag.h; IRQ counters are copied
 * atomically through irq_diag_counters. */

#include "kernel.h"
#include "process.h"

#include "kernel/memory/mk2/pages.h"
#include "kernel/irq/irq_private.h"

#include "diag.h"

/* Common-resident staging block owned by the copy contract. */
extern uint8_t kos_user_copy_staging[];

static uint16_t diag_read_le16(const uint8_t *p)
{
	return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

/* The one Mk2 bank: the caller's own memory. */
#define DIAG_BANK_MAX 0u
#define DIAG_BANK_MASK 0x01u

static uint8_t diag_bank_read(uint8_t bank, uint16_t address, uint8_t *out)
{
	(void)bank;
	kos_pages_copy(kos_caller_map(), address, (const uint8_t *)0,
		       (uint16_t)out, 1u);
	return 1;
}

static uint8_t diag_bank_write(uint8_t bank, uint16_t address, uint8_t value)
{
	(void)bank;
	kos_pages_copy((const uint8_t *)0, (uint16_t)&value, kos_caller_map(),
		       address, 1u);
	return 1;
}

static uint8_t diag_block_byte(uint16_t block, uint8_t offset)
{
	return ((const uint8_t *)block)[offset];
}

static uint16_t diag_block_word(uint16_t block, uint8_t offset)
{
	return diag_read_le16((const uint8_t *)block + offset);
}

void kos_diag_mem_read(uint16_t block)
{
	uint8_t bank;
	uint8_t reserved;
	uint16_t address;
	uint8_t value;

	if (!kos_syscall_block_ok(block,
				  (uint16_t)sizeof(struct
						   kos_diag_mem_read_args))) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	bank = diag_block_byte(block, 0);
	reserved = diag_block_byte(block, 1);
	address = diag_block_word(block, 2);
	if (bank > DIAG_BANK_MAX || reserved != 0 ||
	    address > KOS_DIAG_MEM_READ_MAX) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	if (!diag_bank_read(bank, address, &value)) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	kos_syscall_success(value);
}

void kos_diag_mem_write(uint16_t block)
{
	uint8_t bank;
	uint8_t value;
	uint16_t address;

	if (!kos_syscall_block_ok(block,
				  (uint16_t)sizeof(struct
						   kos_diag_mem_write_args))) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	bank = diag_block_byte(block, 0);
	value = diag_block_byte(block, 1);
	address = diag_block_word(block, 2);
	if (bank > DIAG_BANK_MAX ||
	    address < KOS_DIAG_MEM_WRITE_MIN ||
	    address > KOS_DIAG_MEM_WRITE_MAX) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	if (!diag_bank_write(bank, address, value)) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	kos_syscall_success(0);
}

void kos_diag_io_in(uint16_t block)
{
	struct kos_diag_hw_port request;
	uint8_t port;

	if (!kos_syscall_block_ok(block,
				  (uint16_t)sizeof(struct
						   kos_diag_io_in_args))) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	port = diag_block_byte(block, 0);
	if (port < KOS_DIAG_IO_PORT_MIN) {
		kos_syscall_error(KOS_EINVAL); /* latch alias 00h-0Fh */
		return;
	}
	request.port = port;
	request.value = 0;
	kos_syscall_success(kos_diag_hw_in(&request));
}

void kos_diag_io_out(uint16_t block)
{
	struct kos_diag_hw_port request;
	uint8_t port;

	if (!kos_syscall_block_ok(block,
				  (uint16_t)sizeof(struct
						   kos_diag_io_out_args))) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	port = diag_block_byte(block, 0);
	if (port < KOS_DIAG_IO_PORT_MIN) {
		kos_syscall_error(KOS_EINVAL); /* latch alias 00h-0Fh */
		return;
	}
	request.port = port;
	request.value = diag_block_byte(block, 1);
	kos_diag_hw_out(&request);
	kos_syscall_success(0);
}

void kos_diag_bank_info(void)
{
	kos_syscall_success(((uint16_t)DIAG_BANK_MASK << 8) | 0u);
}

void kos_diag_system_info(uint16_t block)
{
	uint8_t *record;

	if (!kos_syscall_block_ok(block, KOS_DIAG_SYSTEM_INFO_SIZE)) {
		kos_syscall_error(KOS_EINVAL);
		return;
	}
	record = (uint8_t *)block;
	record[0] = (uint8_t)KOS_DIAG_SYSTEM_INFO_SIZE;
	record[1] = (uint8_t)KOS_DIAG_SYSTEM_INFO_ABI;
	record[2] = 0u;
	record[3] = 0u;
	record[4] = (uint8_t)(KOS_COMMON_BASE & 0xFFu);
	record[5] = (uint8_t)(KOS_COMMON_BASE >> 8);
	record[6] = 0u;
	record[7] = 0u;
	/* The executive's dispatch counters, copied by the fixed-core helper:
	 * this body is cold-half code and the image's cold half is the
	 * loaded region, so only the call belongs here. */
	irq_diag_counters(&record[8]);
	kos_syscall_success(KOS_DIAG_SYSTEM_INFO_SIZE);
}
