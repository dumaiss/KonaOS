/** Explicit access to the translated byte queue on /dev/input/keyboard. */
#ifndef KOS_SDK_KEYBOARD_H
#define KOS_SDK_KEYBOARD_H

#include "kos/types.h"
#include "kos/errno.h"

/**
 * Open the keyboard independently of the inherited standard input route.
 * Return a process-owned INPUT channel or negative bind error. A type
 * mismatch attempts to unbind the unexpected channel and returns -KOS_EINVAL.
 * The channel can exist when hardware is unavailable. Use the returned
 * handle only with this device, until keyboard_close or process exit.
 * Serialize foreground access. All readers share one destructive queue.
 */
int keyboard_open(void);

/**
 * Check a live keyboard handle. Return 1 for buffered data, 0 for no
 * available byte or negative call error. The driver may fetch bytes but
 * leaves them queued. A down link or driver backoff can look empty.
 */
int keyboard_poll(int handle);

/**
 * Consume one byte from a live keyboard handle. Return 0..255 including
 * NUL, -KOS_EAGAIN for empty or unavailable input, or another negative
 * call error. No decoding, output flush, waiting loop or automatic retry.
 */
int keyboard_getc(int handle);

/**
 * Read up to length translated bytes without waiting for a full buffer.
 * Supply a live keyboard handle and a writable range visible for the call
 * within 0100h..DFFFh. Return the byte count (possibly zero) or negative
 * error. Length zero is a no-op. A null nonempty destination or length
 * above 4096 returns -KOS_EINVAL. There is no terminator. A short read may
 * split a key sequence. A failed provider copy can already have consumed
 * input. A negative result alone does not establish that retry is safe.
 */
int keyboard_read(int handle, uint8_t *dst, unsigned int length);

/**
 * Append bytes behind the keys that wait to be read, as if somebody had typed
 * them. All readers share one queue, so this is for the program that decides
 * who reads next, such as a desktop that pastes. Return how many of the length
 * bytes had room, zero if none, or a negative error. The queue is short: wait
 * a tick, then send the rest. Null text with a length and lengths above 4096
 * return -KOS_EINVAL.
 */
int keyboard_type(int handle, const void *text, unsigned int length);

/**
 * Release a channel from keyboard_open. Return 0 or a negative unbind
 * error. This does not drain the keyboard queue. Discard the handle on
 * success. Supplying another live channel would close that channel.
 */
int keyboard_close(int handle);

#endif
