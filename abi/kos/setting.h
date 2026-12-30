/**
 * Settings that survive a reset, in flash page 3Eh (docs/settings.md). A
 * setting has a name of 1 to 15 characters and a value of 1 to 64 bytes. They
 * are meant for a few small things that change rarely: a write stops the
 * whole system for some 20 ms, and now and then for a few tenths of a second.
 */

#ifndef KOS_SETTING_H
#define KOS_SETTING_H

#include "kos/types.h"

/** RST30 selector for settings. */
#define KOS_SYSCALL_SETTING  0x14u

#define KOS_SETTING_GET      1u /* value: buffer of `length`. HL = the size
				   * of the value, which can be larger       */
#define KOS_SETTING_SET      2u /* value: `length` bytes; 0 deletes        */
#define KOS_SETTING_NAME     3u /* `length` counts settings from 0; its name
				   * goes to the 16 bytes at `name`          */

#define KOS_SETTING_NAME_MAX  15u
#define KOS_SETTING_VALUE_MAX 64u
#define KOS_SETTING_COUNT_MAX 64u

/**
 * Packed six-byte request. Names end with NUL. KOS_ENOENT: no such setting.
 * KOS_EINVAL: a bad name, size, operation or address. KOS_ENOSPC: the page
 * is full. KOS_EIO: the flash did not take it. After any error the old value
 * is still there.
 */
struct kos_setting_args {
	uint8_t  operation;
	uint8_t  length;
	uint16_t name;
	uint16_t value;
};

#if defined(__SDCC)
_Static_assert(sizeof(struct kos_setting_args) == 6,
	       "setting block must be 6 packed bytes");
#endif

#endif /* KOS_SETTING_H */
