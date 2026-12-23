/**
 * diag.h: SDK implementation/contracts. Public declarations own
 * caller-facing behavior; definitions document local state and ordering.
 */

#ifndef KOS_SDK_DIAG_H
#define KOS_SDK_DIAG_H

#include "kos/types.h"
#include "kos/diag.h"

/**
 * Copy the caller-owned packed request into shared low scratch and invoke
 * the current-map diagnostic. Return the byte/zero or negative errno.
 * Read requests are two bytes; write requests are three. No NULL check.
 */
int diag_mem_read(struct kos_diag_mem_read_args *req);
/**
 * Copy the caller-owned packed request into shared low scratch and invoke
 * the current-map diagnostic. Return the byte/zero or negative errno.
 * Read requests are two bytes; write requests are three. No NULL check.
 */
int diag_mem_write(struct kos_diag_mem_write_args *req);

/**
 * Require readable port(/value) request; marshal into shared scratch,
 * then issue recovery I/O. Return byte/0 or negative errno. Ports10h..FFh
 * accepted by nucleus; this range can include sensitive hardware and is not a
 * normal device-ownership API.
 */
int diag_io_in(struct kos_diag_io_in_args *req);
/**
 * Require readable port(/value) request; marshal into shared scratch,
 * then issue recovery I/O. Return byte/0 or negative errno. Ports10h..FFh
 * accepted by nucleus; this range can include sensitive hardware and is not a
 * normal device-ownership API.
 */
int diag_io_out(struct kos_diag_io_out_args *req);


/**
 * Require writable nonnull nine-byte system-info output. Save caller
 * pointer at scratch+14 beyond returned record0..8, call syscall then copy on
 * success. Return9 or negative errno; SDK does not validate output pointer
 * before direct copy.
 */
int diag_system_info(struct kos_diag_system_info *out);

/** Query the IOC firmware revision once. Returns its unsigned byte or
 * a negative errno for absent provider, transport or malformed reply. */
int diag_ioc_firmware(void);

#endif /* KOS_SDK_DIAG_H */
